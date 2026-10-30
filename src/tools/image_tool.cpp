#include "tools/image_tool.hpp"
#include "tools/io_tools.hpp"
#include "image/image.hpp"
#include "encoding.hpp"
#include "llm_client.hpp"
#include <json.hpp>

#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

using json = nlohmann::json;

namespace {

namespace fs = std::filesystem;

std::string err(const std::string& msg) { return "错误:" + msg; }

// 按扩展名猜 mime,猜不到就当二进制流
std::string mime_from_path(const std::string& path) {
    auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return "application/octet-stream";

    std::string ext;
    for (size_t i = dot + 1; i < path.size(); ++i) {
        ext += static_cast<char>(std::tolower(static_cast<unsigned char>(path[i])));
    }

    if (ext == "png")                   return "image/png";
    if (ext == "jpg" || ext == "jpeg")  return "image/jpeg";
    if (ext == "gif")                   return "image/gif";
    if (ext == "webp")                  return "image/webp";
    if (ext == "bmp")                   return "image/bmp";
    return "application/octet-stream";
}

// ---------- 参数解析 ----------

bool parse_object(const std::string& argument, json& j, std::string& e) {
    j = json::parse(argument, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        e = err("参数不是合法的 JSON 对象");
        return false;
    }
    return true;
}

bool want_string(const json& j, const char* key, std::string& out) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return false;
    out = it->get<std::string>();
    return true;
}

// 整数:容忍模型把 64 写成 64.0;64.7 这种直接拒绝,免得静默截断成 64
bool want_int(const json& j, const char* key, int& out) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return false;

    const double v = it->get<double>();
    if (!std::isfinite(v) || v != std::floor(v)) return false;
    if (v < static_cast<double>(INT_MIN) || v > static_cast<double>(INT_MAX)) return false;

    out = static_cast<int>(v);
    return true;
}

bool want_float(const json& j, const char* key, double& out) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return false;

    const double v = it->get<double>();
    if (!std::isfinite(v)) return false;

    out = v;
    return true;
}

struct Target {
    std::string in;    // 输入文件
    std::string out;   // 输出文件,缺省等于 in(覆盖原图)
};

bool parse_target(const json& j, Target& t, std::string& e) {
    if (!want_string(j, "path", t.in) || t.in.empty()) {
        e = err("缺少非空的字符串参数 path");
        return false;
    }

    t.out = t.in;
    std::string given;
    if (want_string(j, "out_path", given) && !given.empty()) t.out = given;
    return true;
}

// ---------- 路径与写盘 ----------

// 文件名起点(最后一个 / 或 \ 之后)
std::size_t name_begin(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return (slash == std::string::npos) ? 0 : slash + 1;
}

// 临时文件名。必须保留扩展名,否则 Image::save 会把 .tmp 当成未知格式、一律按 png 写
std::string tmp_path_of(const std::string& out) {
    const auto base = name_begin(out);
    const auto dot  = out.find_last_of('.');
    if (dot == std::string::npos || dot <= base) return out + ".tmp";
    return out.substr(0, dot) + ".tmp" + out.substr(dot);
}

std::string ext_of(const std::string& path) {
    const auto base = name_begin(path);
    const auto dot  = path.find_last_of('.');
    if (dot == std::string::npos || dot <= base) return std::string();

    std::string ext;
    for (std::size_t i = dot + 1; i < path.size(); ++i) {
        ext += static_cast<char>(std::tolower(static_cast<unsigned char>(path[i])));
    }
    return ext;
}

std::string format_note(const std::string& path) {
    const std::string ext = ext_of(path);
    if (ext.empty())                   return "未知(写回时按 png 处理)";
    if (ext == "png")                  return "png(无损,精灵图推荐)";
    if (ext == "jpg" || ext == "jpeg") return "jpeg(有损,反复写入会累积画质损失)";
    if (ext == "bmp")                  return "bmp(无压缩,文件较大)";
    if (ext == "tga")                  return "tga";
    return ext + "(未知扩展名,写回时按 png 处理)";
}

// 覆盖 jpg 每次都是一次重新编码,提醒一句
std::string lossy_note(const std::string& path) {
    const std::string ext = ext_of(path);
    if (ext == "jpg" || ext == "jpeg") {
        return "\n注意:输出是 jpeg(有损),反复操作会累积画质损失;精灵图建议先转成 png";
    }
    return std::string();
}

std::string human_size(std::size_t n) {
    char buf[32] = {0};
    if (n < 1024) return std::to_string(n) + " B";

    const double kb = static_cast<double>(n) / 1024.0;
    if (kb < 1024.0) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", kb);
        return buf;
    }
    std::snprintf(buf, sizeof(buf), "%.1f MB", kb / 1024.0);
    return buf;
}

std::string num(double v) {
    char buf[32] = {0};
    std::snprintf(buf, sizeof(buf), "%g", v);
    return buf;
}

std::string size_of(const Image& img) {
    return std::to_string(img.width()) + "x" + std::to_string(img.height());
}

bool load_image(const std::string& path, Image& img, std::string& e) {
    if (!img.load(path)) {
        e = err("无法读取图片(文件不存在或格式不支持): " + path);
        return false;
    }
    return true;
}

// 写盘三步:先写临时文件 -> 删旧图 -> 临时文件改名成目标。
// 任何一步失败,旧图都还在(最多残留一个 .tmp),不会出现"原图被截断成 0 字节"的状态
bool commit(const Image& img, const std::string& out, std::string& e) {
    if (img.empty()) {
        e = err("没有可写出的图像");
        return false;
    }

    const fs::path dst = encoding::to_path(out);
    if (dst.empty()) {
        e = err("输出路径不是合法的 UTF-8: " + out);
        return false;
    }

    std::error_code ec;
    const fs::path parent = dst.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
        if (ec) {
            e = err("无法创建目录 " + encoding::path_to_utf8(parent) + ": " + ec.message());
            return false;
        }
    }

    const std::string tmp = tmp_path_of(out);

    // 1) 写临时文件。这一步失败时原图一个字节都没动
    if (!img.save(tmp)) {
        std::error_code ignored;
        fs::remove(encoding::to_path(tmp), ignored);
        e = err("写临时文件失败: " + tmp);
        return false;
    }

    // 2) 删旧图。本来就不存在不算错(第一次生成新文件就是这个情况)
    if (fs::exists(dst, ec)) {
        fs::remove(dst, ec);
        if (ec) {
            std::error_code ignored;
            fs::remove(encoding::to_path(tmp), ignored);
            e = err("无法删除原文件 " + out + ": " + ec.message() + "(可能被其它程序占用)");
            return false;
        }
    }

    // 3) 改名成目标
    fs::rename(encoding::to_path(tmp), dst, ec);
    if (ec) {
        e = err("改名失败,新内容留在 " + tmp + ": " + ec.message());
        return false;
    }
    return true;
}

} // namespace

std::string ImageTool::recognize_image(const std::string& argument,
                                      const std::function<LLMClient()>& provider) {
    auto j = json::parse(argument, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        return "错误:参数不是合法的 JSON 对象";
    }
    if (!j.contains("path") || !j["path"].is_string()) {
        return "错误:缺少字符串参数 path";
    }

    const std::string path = j["path"].get<std::string>();
    if (path.empty()) {
        return "错误:path 为空";
    }
    if (!j.contains("requirement") || !j["requirement"].is_string()) {
        return "错误:缺少字符串参数 requirement";
    }

    const std::string requirement = j["requirement"].get<std::string>();
    if (requirement.empty()) {
        return "错误:requirement 为空";
    }
    if (!provider) {
        return "错误:视觉模型的客户端未配置";
    }

    const std::string b64 = IO::read_image_base64(path);
    if (b64.empty()) {
        return "错误:无法读取文件 " + path;
    }

    const std::string data_url = "data:" + mime_from_path(path) + ";base64," + b64;
    const json messages = json::array({
        {
            {"role", "user"},
            {"content", json::array({
                {
                    {"type", "text"},
                    {"text", requirement}
                },
                {
                    {"type", "image_url"},
                    {"image_url", {
                        {"url", data_url},
                        {"detail", "auto"}
                    }}
                }
            })}
        }
    });

    LLMClient client = provider();   // 每次调用现取一份,不跟主代理共用同一个对象
    const auto reply = client.chat(messages, json::array());
    if (!reply || !reply->contains("content")) {
        return "错误:图片识别请求失败或响应缺少 content";
    }

    const auto& content = (*reply)["content"];
    if (content.is_string()) {
        return content.get<std::string>();
    }
    if (content.is_array()) {
        std::string text;
        for (const auto& part : content) {
            if (part.is_object() && part.contains("text") && part["text"].is_string()) {
                if (!text.empty()) text += '\n';
                text += part["text"].get<std::string>();
            }
        }
        if (!text.empty()) return text;
    }

    return "错误:图片识别响应中没有可用文本";
}

// ---------------- 图像编辑 ----------------

std::string ImageTool::image_info(const std::string& argument) {
    json j;
    std::string e;
    if (!parse_object(argument, j, e)) return e;

    std::string path;
    if (!want_string(j, "path", path) || path.empty()) return err("缺少非空的字符串参数 path");

    Image img;
    if (!load_image(path, img, e)) return e;

    std::string out;
    out += "路径: " + path + "\n";
    out += "尺寸: " + size_of(img) + "\n";
    out += "通道: " + std::to_string(img.channels());
    out += img.hasAlpha() ? "(含 alpha,可直接 trim / 去背景)\n"
                          : "(无 alpha,trim 之前需要先转 RGBA)\n";
    out += "格式: " + format_note(path) + "\n";

    std::error_code ec;
    const auto bytes = fs::file_size(encoding::to_path(path), ec);
    if (!ec) out += "文件大小: " + human_size(static_cast<std::size_t>(bytes)) + "\n";

    if (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

std::string ImageTool::image_convert(const std::string& argument) {
    json j;
    std::string e;
    if (!parse_object(argument, j, e)) return e;

    Target t;
    if (!parse_target(j, t, e)) return e;

    Image img;
    if (!load_image(t.in, img, e)) return e;

    if (!commit(img, t.out, e)) return e;

    return "已重新编码 " + t.in + " -> " + t.out + " (" + size_of(img) + ", " +
           std::to_string(img.channels()) + " 通道)" + lossy_note(t.out);
}

std::string ImageTool::image_convert_rgba(const std::string& argument) {
    json j;
    std::string e;
    if (!parse_object(argument, j, e)) return e;

    Target t;
    if (!parse_target(j, t, e)) return e;

    Image img;
    if (!load_image(t.in, img, e)) return e;

    if (img.hasAlpha()) {
        if (t.out == t.in) return t.in + " 已经是 4 通道(含 alpha),未改动";
        if (!commit(img, t.out, e)) return e;
        return "已另存 " + t.in + " -> " + t.out + " (" + size_of(img) + ", 4 通道,内容未变)";
    }

    if (!img.convertToRGBA()) {
        return err("补 alpha 失败(只支持 3 通道图,灰度/调色板图请先转成 RGB)");
    }
    if (!commit(img, t.out, e)) return e;

    return "已补 alpha " + t.in + " -> " + t.out + " (" + size_of(img) +
           ", 3 通道 -> 4 通道,alpha 全不透明)" + lossy_note(t.out);
}

std::string ImageTool::image_crop(const std::string& argument) {
    json j;
    std::string e;
    if (!parse_object(argument, j, e)) return e;

    Target t;
    if (!parse_target(j, t, e)) return e;

    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    if (!want_int(j, "x", x) || !want_int(j, "y", y) ||
        !want_int(j, "w", w) || !want_int(j, "h", h)) {
        return err("需要整数参数 x / y / w / h(单位像素,原点在左上角)");
    }
    if (x < 0 || y < 0 || w <= 0 || h <= 0) {
        return err("x / y 不能为负,w / h 必须大于 0");
    }

    Image img;
    if (!load_image(t.in, img, e)) return e;

    if (x > img.width() || y > img.height() ||
        w > img.width() - x || h > img.height() - y) {
        return err("裁剪区域超出图片范围(图片 " + size_of(img) + ",请求 x=" + std::to_string(x) +
                   " y=" + std::to_string(y) + " w=" + std::to_string(w) +
                   " h=" + std::to_string(h) + ")");
    }

    Image out = img.crop_new(x, y, w, h);
    if (out.empty()) return err("裁剪失败");

    if (!commit(out, t.out, e)) return e;

    return "已裁剪 " + t.in + ": " + size_of(img) + " -> " + size_of(out) +
           " (x=" + std::to_string(x) + " y=" + std::to_string(y) +
           " w=" + std::to_string(w) + " h=" + std::to_string(h) + "),保存到 " + t.out +
           lossy_note(t.out);
}

std::string ImageTool::image_resize(const std::string& argument) {
    json j;
    std::string e;
    if (!parse_object(argument, j, e)) return e;

    Target t;
    if (!parse_target(j, t, e)) return e;

    const bool has_w  = j.contains("w");
    const bool has_h  = j.contains("h");
    const bool has_sx = j.contains("scale_x");
    const bool has_sy = j.contains("scale_y");

    if (has_w != has_h)   return err("w 和 h 必须同时给出");
    if (has_sx != has_sy) return err("scale_x 和 scale_y 必须同时给出");
    if (has_w == has_sx) {
        return err("参数二选一:w + h(指定像素尺寸),或 scale_x + scale_y(按比例)");
    }

    Image img;
    if (!load_image(t.in, img, e)) return e;

    Image out;
    std::string how;
    if (has_w) {
        int w = 0;
        int h = 0;
        if (!want_int(j, "w", w) || !want_int(j, "h", h)) return err("w / h 必须是整数");
        if (w <= 0 || h <= 0) return err("w / h 必须大于 0");

        out = img.resize_new(w, h);
        how = "固定尺寸";
    } else {
        double sx = 0.0;
        double sy = 0.0;
        if (!want_float(j, "scale_x", sx) || !want_float(j, "scale_y", sy)) {
            return err("scale_x / scale_y 必须是数字");
        }
        if (sx <= 0.0 || sy <= 0.0) return err("scale_x / scale_y 必须大于 0");

        out = img.scale_new(static_cast<float>(sx), static_cast<float>(sy));
        how = "按比例 " + num(sx) + "x" + num(sy);
    }

    if (out.empty()) return err("缩放失败(目标尺寸需要落在 1-8192 之间)");
    if (!commit(out, t.out, e)) return e;

    return "已缩放 " + t.in + ": " + size_of(img) + " -> " + size_of(out) + " (" + how +
           ",最近邻插值),保存到 " + t.out + lossy_note(t.out);
}

std::string ImageTool::image_trim(const std::string& argument) {
    json j;
    std::string e;
    if (!parse_object(argument, j, e)) return e;

    Target t;
    if (!parse_target(j, t, e)) return e;

    Image img;
    if (!load_image(t.in, img, e)) return e;

    bool added_alpha = false;
    if (!img.hasAlpha()) {
        if (!img.convertToRGBA()) {
            return err("裁边需要 alpha 通道,而这张图既不是 3 通道也不是 4 通道,无法自动补");
        }
        added_alpha = true;
    }

    const std::string before = size_of(img);
    Image out = img.trim_new();
    if (out.empty()) {
        return err("裁边失败(整张图都是透明的,没有可保留的内容)");
    }

    if (!commit(out, t.out, e)) return e;

    std::string msg = "已裁边 " + t.in + ": " + before + " -> " + size_of(out);
    if (before == size_of(out)) msg += "(没有可裁的空白,尺寸未变)";
    msg += ",保存到 " + t.out;
    if (added_alpha) msg += "\n提示:原图没有 alpha,已自动补成 4 通道(alpha 全不透明)";
    return msg + lossy_note(t.out);
}

std::string ImageTool::image_remove_bg(const std::string& argument) {
    json j;
    std::string e;
    if (!parse_object(argument, j, e)) return e;

    Target t;
    if (!parse_target(j, t, e)) return e;

    Image img;
    if (!load_image(t.in, img, e)) return e;

    // 模型不在时直接说清楚,别让模型反复重试一个注定失败的调用
    const std::string model = Image::model_path();
    std::error_code ec;
    if (!fs::exists(encoding::to_path(model), ec)) {
        return err("找不到去背景模型 " + model + "(相对当前工作目录),请把 u2netp.onnx 放到该路径");
    }

    Image out = img.removeBackground_new();
    if (out.empty()) {
        return err("去背景失败(模型加载失败或推理出错),原图未改动");
    }

    if (!commit(out, t.out, e)) return e;

    return "已去背景 " + t.in + " -> " + t.out + " (" + size_of(out) +
           ", 4 通道,背景已透明)\n建议再调 recognize_image 确认抠图效果" + lossy_note(t.out);
}
