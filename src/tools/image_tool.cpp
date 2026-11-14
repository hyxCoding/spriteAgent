#include "tools/image_tool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <json.hpp>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "adapter/adapter.hpp"
#include "adapter/mime.hpp"
#include "encoding.hpp"
#include "image/image.hpp"
#include "image/image_stitcher.hpp"
#include "json_util.hpp"
#include "llm_client.hpp"
#include "str_util.hpp"
#include "tools/io_tools.hpp"

using json = nlohmann::json;

namespace
{

namespace fs = std::filesystem;

// 和 Image::MAX_IMAGE_DIMENSION 保持一致。那个常量是 private,这里没法直接引用
constexpr long long kMaxDim = 8192;

// ---------- 参数解析 ----------
// 约定:所有"解析 / 读图 / 写盘"的辅助函数都用 ToolResult& 回填失败原因。
// 默认构造的 ToolResult 是 Ok,所以调用方统一写 if (!helper(...)) return e;
// 失败文本里不带 "错误:" 前缀,那个前缀由 Agent 写回上下文时统一加

// 只负责把 json_util 的失败翻译成给模型看的一句话,解析规则本身不在这里
bool parse_object(const std::string& argument, json& j, ToolResult& e)
{
    if (json_util::as_object(argument, j))
        return true;
    e = tool_fail("参数不是合法的 JSON 对象");
    return false;
}

struct Target
{
    std::string in;   // 输入文件
    std::string out;  // 输出文件,缺省等于 in(覆盖原图)
};

bool parse_target(const json& j, Target& t, ToolResult& e)
{
    if (!json_util::get_str(j, "path", t.in) || t.in.empty())
    {
        e = tool_fail("缺少非空的字符串参数 path");
        return false;
    }

    t.out = t.in;
    std::string given;
    if (json_util::get_str(j, "out_path", given) && !given.empty())
        t.out = given;
    return true;
}

// 拼接用的一帧:要么直接是一张图,要么是"从某张图里裁出这块矩形"
struct FrameSpec
{
    std::string path;
    bool has_rect = false;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

bool parse_frames(const json& j, std::vector<FrameSpec>& out, ToolResult& e)
{
    auto it = j.find("frames");
    if (it == j.end() || !it->is_array())
    {
        e = tool_fail("缺少数组参数 frames");
        return false;
    }
    if (it->empty())
    {
        e = tool_fail("frames 不能为空");
        return false;
    }
    if (it->size() > 4096)
    {
        e = tool_fail("frames 数量过多(上限 4096)");
        return false;
    }

    for (std::size_t i = 0; i < it->size(); ++i)
    {
        const auto& item = (*it)[i];
        const std::string at = "frames[" + std::to_string(i) + "]";

        FrameSpec f;
        if (item.is_string())
        {
            f.path = item.get<std::string>();
        }
        else if (item.is_object())
        {
            if (!json_util::get_str(item, "path", f.path))
            {
                e = tool_fail(at + " 缺少字符串字段 path");
                return false;
            }

            // 四个坐标只要出现一个,就必须四个齐全
            if (item.contains("x") || item.contains("y") || item.contains("w")
                || item.contains("h"))
            {
                if (!json_util::get_int(item, "x", f.x) || !json_util::get_int(item, "y", f.y)
                    || !json_util::get_int(item, "w", f.w) || !json_util::get_int(item, "h", f.h))
                {
                    e = tool_fail(at + " 的裁剪矩形需要 x / y / w / h 四个整数同时给出");
                    return false;
                }
                if (f.x < 0 || f.y < 0 || f.w <= 0 || f.h <= 0)
                {
                    e = tool_fail(at + " 的 x / y 不能为负,w / h 必须大于 0");
                    return false;
                }
                f.has_rect = true;
            }
        }
        else
        {
            e = tool_fail(at + " 必须是图片路径字符串,或 {path,x,y,w,h} 对象");
            return false;
        }

        if (f.path.empty())
        {
            e = tool_fail(at + " 的 path 为空");
            return false;
        }
        out.push_back(std::move(f));
    }
    return true;
}

// 可选的整数字段:没给就保持 out 原值不动
bool opt_int(const json& j, const char* key, int& out, ToolResult& e)
{
    if (json_util::get_int_opt(j, key, out))
        return true;
    e = tool_fail(std::string("参数 ") + key + " 必须是整数");
    return false;
}

// 可选的 0-1 之间的小数字段(含 0 和 1):没给就保持 out 原值不动
bool opt_ratio(const json& j, const char* key, float& out, ToolResult& e)
{
    if (!j.contains(key))
        return true;

    double v = 0.0;
    if (!json_util::get_num(j, key, v))
    {
        e = tool_fail(std::string("参数 ") + key + " 必须是数字");
        return false;
    }
    if (v < 0.0 || v > 1.0)
    {
        e = tool_fail(std::string("参数 ") + key + " 必须在 0 到 1 之间");
        return false;
    }
    out = static_cast<float>(v);
    return true;
}

// ---------- 路径与写盘 ----------

// 文件名起点(最后一个 / 或 \ 之后)
std::size_t name_begin(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return (slash == std::string::npos) ? 0 : slash + 1;
}

// 临时文件名。必须保留扩展名,否则 Image::save 会把 .tmp 当成未知格式、一律按 png 写
std::string tmp_path_of(const std::string& out)
{
    const auto base = name_begin(out);
    const auto dot = out.find_last_of('.');
    if (dot == std::string::npos || dot <= base)
        return out + ".tmp";
    return out.substr(0, dot) + ".tmp" + out.substr(dot);
}

std::string format_note(const std::string& path)
{
    const std::string ext = str::file_ext(path);
    if (ext.empty())
        return "未知(写回时按 png 处理)";
    if (ext == "png")
        return "png(无损,精灵图推荐)";
    if (ext == "jpg" || ext == "jpeg")
        return "jpeg(有损,反复写入会累积画质损失)";
    if (ext == "bmp")
        return "bmp(无压缩,文件较大)";
    if (ext == "tga")
        return "tga";
    return ext + "(未知扩展名,写回时按 png 处理)";
}

// 覆盖 jpg 每次都是一次重新编码,提醒一句
std::string lossy_note(const std::string& path)
{
    const std::string ext = str::file_ext(path);
    if (ext == "jpg" || ext == "jpeg")
    {
        return "\n注意:输出是 jpeg(有损),反复操作会累积画质损失;精灵图建议先转成 png";
    }
    return std::string();
}

std::string human_size(std::size_t n)
{
    char buf[32] = {0};
    if (n < 1024)
        return std::to_string(n) + " B";

    const double kb = static_cast<double>(n) / 1024.0;
    if (kb < 1024.0)
    {
        std::snprintf(buf, sizeof(buf), "%.1f KB", kb);
        return buf;
    }
    std::snprintf(buf, sizeof(buf), "%.1f MB", kb / 1024.0);
    return buf;
}

std::string num(double v)
{
    char buf[32] = {0};
    std::snprintf(buf, sizeof(buf), "%g", v);
    return buf;
}

std::string size_of(const Image& img)
{
    return std::to_string(img.width()) + "x" + std::to_string(img.height());
}

bool load_image(const std::string& path, Image& img, ToolResult& e)
{
    if (!img.load(path))
    {
        e = tool_fail("无法读取图片(文件不存在或格式不支持): " + path);
        return false;
    }
    return true;
}

// 用临时文件替换目标:删旧图 -> 改名。
// 删不掉时旧图还在(只残留一个 tmp);改名失败时新内容留在 tmp 里,不会丢
bool promote(const std::string& tmp, const std::string& out, ToolResult& e)
{
    const fs::path dst = encoding::to_path(out);
    if (dst.empty())
    {
        e = tool_fail("输出路径不是合法的 UTF-8: " + out);
        return false;
    }

    std::error_code ec;
    if (fs::exists(dst, ec))
    {
        fs::remove(dst, ec);
        if (ec)
        {
            std::error_code ignored;
            fs::remove(encoding::to_path(tmp), ignored);
            e = tool_fail("无法删除原文件 " + out + ": " + ec.message() + "(可能被其它程序占用)");
            return false;
        }
    }

    fs::rename(encoding::to_path(tmp), dst, ec);
    if (ec)
    {
        e = tool_fail("改名失败,新内容留在 " + tmp + ": " + ec.message());
        return false;
    }
    return true;
}

// 写盘三步:先写临时文件 -> 删旧图 -> 临时文件改名成目标。
// 任何一步失败,旧图都还在(最多残留一个 .tmp),不会出现"原图被截断成 0 字节"的状态
bool commit(const Image& img, const std::string& out, ToolResult& e)
{
    if (img.empty())
    {
        e = tool_fail("没有可写出的图像");
        return false;
    }
    if (!IO::ensure_parent_dir(out, e))
        return false;

    const std::string tmp = tmp_path_of(out);

    // 1) 写临时文件。这一步失败时原图一个字节都没动
    if (!img.save(tmp))
    {
        std::error_code ignored;
        fs::remove(encoding::to_path(tmp), ignored);
        e = tool_fail("写临时文件失败: " + tmp);
        return false;
    }

    // 2) 删旧图 + 3) 改名
    return promote(tmp, out, e);
}

// 读整个文件为原始字节。图生图要把原图原样发出去,解码再编码既掉画质又慢
bool read_binary(const std::string& path, std::string& out, ToolResult& e)
{
    std::ifstream f(encoding::to_path(path), std::ios::binary | std::ios::ate);
    if (!f)
    {
        e = tool_fail("无法打开文件: " + path);
        return false;
    }

    const std::streamsize size = f.tellg();
    if (size <= 0)
    {
        e = tool_fail("文件为空或大小读取失败: " + path);
        return false;
    }

    f.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(size));
    if (!f.read(out.data(), size))
    {
        e = tool_fail("读取文件失败: " + path);
        return false;
    }
    return true;
}

// 原样写字节。生成的图片是服务端已经编好的 png/jpeg/webp,解码再编码只会掉画质,
// 所以这里不经过 Image,直接把响应里的字节落盘。落盘顺序和 commit 一致
bool write_bytes_atomic(const std::string& out, const std::string& bytes, ToolResult& e)
{
    if (!IO::ensure_parent_dir(out, e))
        return false;

    const std::string tmp = tmp_path_of(out);
    {
        std::ofstream f(encoding::to_path(tmp), std::ios::binary | std::ios::trunc);
        if (!f)
        {
            e = tool_fail("无法创建临时文件: " + tmp);
            return false;
        }
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        f.close();
        if (!f)
        {
            std::error_code ignored;
            fs::remove(encoding::to_path(tmp), ignored);
            e = tool_fail("写临时文件失败: " + tmp);
            return false;
        }
    }  // 必须先关文件再改名:Windows 上文件还开着时 rename 会失败

    return promote(tmp, out, e);
}

// 只认最常见的三种格式。请求里虽然固定写了 output_format=png,但服务端不一定听,
// 所以落盘前看一眼文件头:不是 png 也照存,只把真实格式报给调用方 ——
// 否则会写出一个扩展名骗人的文件,后面每个工具都按错误的解码器去读,而图还能打开,
// 极难排查
std::string sniff_image_format(const std::string& b)
{
    // 越界读一律当 0,短到不足 3 字节的输入自然落到"认不出"
    const auto at = [&b](std::size_t i) -> unsigned char
    { return i < b.size() ? static_cast<unsigned char>(b[i]) : 0; };

    // PNG: 89 50 4E 47
    if (at(0) == 0x89 && at(1) == 'P' && at(2) == 'N' && at(3) == 'G')
        return "png";

    // JPEG: FF D8 FF(第四个字节是段标记,不固定)
    if (at(0) == 0xFF && at(1) == 0xD8 && at(2) == 0xFF)
        return "jpg";

    // WEBP: "RIFF" + 4 字节长度 + "WEBP"
    if (b.size() >= 12 && b.compare(0, 4, "RIFF") == 0 && b.compare(8, 4, "WEBP") == 0)
        return "webp";

    return std::string();
}

}  // namespace

ToolResult ImageTool::recognize_image(const std::string& argument, const ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    std::string path;
    if (!json_util::get_str(j, "path", path))
        return tool_fail("缺少字符串参数 path");
    if (path.empty())
        return tool_fail("path 为空");

    std::string requirement;
    if (!json_util::get_str(j, "requirement", requirement))
        return tool_fail("缺少字符串参数 requirement");
    if (requirement.empty())
        return tool_fail("requirement 为空");

    // 以前这里判的是 std::function 空不空,而它永远有个默认实现,等于没判。
    // 现在客户端是值,按"模型名都没填"判定没配
    if (ctx.vision_client.config.model.empty())
    {
        return tool_fail("视觉模型的客户端未配置");
    }

    const std::string b64 = IO::read_image_base64(path);
    if (b64.empty())
    {
        return tool_fail("无法读取文件 " + path);
    }

    // 单轮多模态：图片数据只走这一次请求，不写进对话上下文。
    // 上下文里留的是 path，想再看一次就再调一次本工具
    adapter::VisionRequest req;
    req.prompt = requirement;
    req.image_url = adapter::make_data_url(adapter::mime_from_path(path), b64);
    req.detail = "auto";

    LLMClient client = ctx.vision_client;  // 拷一份,不跟主代理共用同一个对象
    auto res = client.vision(req);
    if (!res)
    {
        // 把底层 Err 带上去:key 错了就是 Auth,连不上就是 Transport
        return tool_fail(res.err, "图片识别请求失败: " + res.detail);
    }

    const std::string& text = res.value.message.text;
    if (text.empty())
    {
        return tool_fail("图片识别响应中没有可用文本");
    }
    return tool_ok(text);
}

ToolResult ImageTool::generate_image(const std::string& argument, const ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    std::string prompt;
    if (!json_util::get_str(j, "prompt", prompt))
        return tool_fail("缺少字符串参数 prompt");
    if (prompt.empty())
        return tool_fail("prompt 为空");

    std::string out_path;
    if (!json_util::get_str(j, "out_path", out_path))
        return tool_fail("缺少字符串参数 out_path");
    if (out_path.empty())
        return tool_fail("out_path 为空");

    if (ctx.image_gen_client.config.model.empty())
    {
        return tool_fail("生图模型的客户端未配置");
    }

    LLMClient client = ctx.image_gen_client;  // 拷一份,不跟主代理共用同一个对象

    // 生图统一按 png 落盘,所以 out_path 必须是 .png
    if (str::file_ext(out_path) != "png")
    {
        return tool_fail("out_path 的扩展名必须是 .png");
    }

    // 输入图(可选):给了就是图生图。上限 3 张,只认 png/jpg/jpeg/webp ——
    // 别的格式要先解码再编码才发得出去,不值得,直接让调用方自己转
    constexpr std::size_t kMaxInputImages = 3;
    std::vector<adapter::ImageInput> inputs;
    ToolResult e;

    const auto paths_it = j.find("image_paths");
    if (paths_it != j.end() && !paths_it->is_null())
    {
        if (!paths_it->is_array())
            return tool_fail("image_paths 必须是字符串数组");

        if (paths_it->size() > kMaxInputImages)
        {
            return tool_fail("image_paths 最多 " + std::to_string(kMaxInputImages) + " 张,当前给了 "
                             + std::to_string(paths_it->size()) + " 张");
        }

        for (const auto& item : *paths_it)
        {
            if (!item.is_string())
                return tool_fail("image_paths 里必须全是字符串路径");

            const std::string path = item.get<std::string>();
            const std::string ext = str::file_ext(path);
            if (ext != "png" && ext != "jpg" && ext != "jpeg" && ext != "webp")
            {
                return tool_fail("输入图 " + path + " 的格式不支持,只能是 png / jpg / jpeg / webp");
            }

            adapter::ImageInput input;
            if (!read_binary(path, input.data, e))
                return e;
            input.mime = adapter::mime_from_path(path);
            inputs.push_back(std::move(input));
        }
    }

    adapter::ImageGenRequest req;
    req.prompt = prompt;
    req.images = std::move(inputs);

    std::string size;
    if (json_util::get_str_opt(j, "size", size) && !size.empty())
        req.size = size;

    std::string background;
    if (json_util::get_str_opt(j, "background", background) && !background.empty())
        req.background = background;

    auto res = client.image_gen(req);
    if (!res)
    {
        return tool_fail(res.err, "生图请求失败: " + res.detail);
    }

    if (res.value.images.empty())
    {
        return tool_fail("生图响应里没有图片");
    }

    // 适配层已经按配置把 url 下载成字节、或把 base64 解好码,这里拿到的是能直接落盘的内容
    std::string bytes = std::move(res.value.images.front());

    // 认不出格式就不写盘 —— 那大概率不是图片,存下去只会变成垃圾文件
    const std::string real = sniff_image_format(bytes);
    if (real.empty())
        return tool_fail("生图响应不是可识别的图片(png / jpg / webp)");

    if (!write_bytes_atomic(out_path, bytes, e))
        return e;

    std::string out = "已生成图片: " + out_path + "\n";
    if (!req.images.empty())
        out += "输入图: " + std::to_string(req.images.size()) + " 张\n";
    out += "文件大小: " + human_size(bytes.size()) + "\n";

    // 请求的是 png,拿到的却是别的格式:照存,但必须说清楚,
    // 否则调用方会按 .png 的假设去用它
    if (real != "png")
    {
        out += "注意:服务端返回的是 " + real + " 图片,不是请求的 png;已原样写入 .png 文件,"
               "扩展名与内容不符,后续按扩展名判断格式的地方会出错\n";
    }

    // 顺手读回来报个尺寸。读不出来不算失败 —— 文件已经写好了
    Image img;
    if (img.load(out_path))
        out += "尺寸: " + size_of(img) + ", 通道: " + std::to_string(img.channels()) + "\n";

    if (!out.empty() && out.back() == '\n')
        out.pop_back();
    return tool_ok(std::move(out));
}

// ---------------- 图像编辑 ----------------

ToolResult ImageTool::image_info(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string path;
    if (!json_util::get_str(j, "path", path) || path.empty())
        return tool_fail("缺少非空的字符串参数 path");

    Image img;
    if (!load_image(path, img, e))
        return e;

    std::string out;
    out += "路径: " + path + "\n";
    out += "尺寸: " + size_of(img) + "\n";
    out += "通道: " + std::to_string(img.channels());
    out += img.hasAlpha() ? "(含 alpha,可直接 trim / 去背景)\n"
                          : "(无 alpha,trim 之前需要先转 RGBA)\n";
    out += "格式: " + format_note(path) + "\n";

    std::error_code ec;
    const auto bytes = fs::file_size(encoding::to_path(path), ec);
    if (!ec)
        out += "文件大小: " + human_size(static_cast<std::size_t>(bytes)) + "\n";

    if (!out.empty() && out.back() == '\n')
        out.pop_back();
    return tool_ok(std::move(out));
}

ToolResult ImageTool::image_convert(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    Target t;
    if (!parse_target(j, t, e))
        return e;

    Image img;
    if (!load_image(t.in, img, e))
        return e;

    if (!commit(img, t.out, e))
        return e;

    return tool_ok("已重新编码 " + t.in + " -> " + t.out + " (" + size_of(img) + ", "
                   + std::to_string(img.channels()) + " 通道)" + lossy_note(t.out));
}

ToolResult ImageTool::image_convert_rgba(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    Target t;
    if (!parse_target(j, t, e))
        return e;

    Image img;
    if (!load_image(t.in, img, e))
        return e;

    if (img.hasAlpha())
    {
        if (t.out == t.in)
            return tool_ok(t.in + " 已经是 4 通道(含 alpha),未改动");
        if (!commit(img, t.out, e))
            return e;
        return tool_ok("已另存 " + t.in + " -> " + t.out + " (" + size_of(img)
                       + ", 4 通道,内容未变)");
    }

    if (!img.convertToRGBA())
    {
        return tool_fail("补 alpha 失败(只支持 3 通道图,灰度/调色板图请先转成 RGB)");
    }
    if (!commit(img, t.out, e))
        return e;

    return tool_ok("已补 alpha " + t.in + " -> " + t.out + " (" + size_of(img)
                   + ", 3 通道 -> 4 通道,alpha 全不透明)" + lossy_note(t.out));
}

ToolResult ImageTool::image_crop(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    Target t;
    if (!parse_target(j, t, e))
        return e;

    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    if (!json_util::get_int(j, "x", x) || !json_util::get_int(j, "y", y)
        || !json_util::get_int(j, "w", w) || !json_util::get_int(j, "h", h))
    {
        return tool_fail("需要整数参数 x / y / w / h(单位像素,原点在左上角)");
    }
    if (x < 0 || y < 0 || w <= 0 || h <= 0)
    {
        return tool_fail("x / y 不能为负,w / h 必须大于 0");
    }

    Image img;
    if (!load_image(t.in, img, e))
        return e;

    if (x > img.width() || y > img.height() || w > img.width() - x || h > img.height() - y)
    {
        return tool_fail("裁剪区域超出图片范围(图片 " + size_of(img)
                         + ",请求 x=" + std::to_string(x) + " y=" + std::to_string(y)
                         + " w=" + std::to_string(w) + " h=" + std::to_string(h) + ")");
    }

    Image out = img.crop_new(x, y, w, h);
    if (out.empty())
        return tool_fail("裁剪失败");

    if (!commit(out, t.out, e))
        return e;

    return tool_ok("已裁剪 " + t.in + ": " + size_of(img) + " -> " + size_of(out) + " (x="
                   + std::to_string(x) + " y=" + std::to_string(y) + " w=" + std::to_string(w)
                   + " h=" + std::to_string(h) + "),保存到 " + t.out + lossy_note(t.out));
}

ToolResult ImageTool::image_resize(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    Target t;
    if (!parse_target(j, t, e))
        return e;

    const bool has_w = j.contains("w");
    const bool has_h = j.contains("h");
    const bool has_sx = j.contains("scale_x");
    const bool has_sy = j.contains("scale_y");

    if (has_w != has_h)
        return tool_fail("w 和 h 必须同时给出");
    if (has_sx != has_sy)
        return tool_fail("scale_x 和 scale_y 必须同时给出");
    if (has_w == has_sx)
    {
        return tool_fail("参数二选一:w + h(指定像素尺寸),或 scale_x + scale_y(按比例)");
    }

    Image img;
    if (!load_image(t.in, img, e))
        return e;

    Image out;
    std::string how;
    if (has_w)
    {
        int w = 0;
        int h = 0;
        if (!json_util::get_int(j, "w", w) || !json_util::get_int(j, "h", h))
            return tool_fail("w / h 必须是整数");
        if (w <= 0 || h <= 0)
            return tool_fail("w / h 必须大于 0");

        out = img.resize_new(w, h);
        how = "固定尺寸";
    }
    else
    {
        double sx = 0.0;
        double sy = 0.0;
        if (!json_util::get_num(j, "scale_x", sx) || !json_util::get_num(j, "scale_y", sy))
        {
            return tool_fail("scale_x / scale_y 必须是数字");
        }
        if (sx <= 0.0 || sy <= 0.0)
            return tool_fail("scale_x / scale_y 必须大于 0");

        out = img.scale_new(static_cast<float>(sx), static_cast<float>(sy));
        how = "按比例 " + num(sx) + "x" + num(sy);
    }

    if (out.empty())
        return tool_fail("缩放失败(目标尺寸需要落在 1-8192 之间)");
    if (!commit(out, t.out, e))
        return e;

    return tool_ok("已缩放 " + t.in + ": " + size_of(img) + " -> " + size_of(out) + " (" + how
                   + ",最近邻插值),保存到 " + t.out + lossy_note(t.out));
}

ToolResult ImageTool::image_trim(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    Target t;
    if (!parse_target(j, t, e))
        return e;

    Image img;
    if (!load_image(t.in, img, e))
        return e;

    bool added_alpha = false;
    if (!img.hasAlpha())
    {
        if (!img.convertToRGBA())
        {
            return tool_fail("裁边需要 alpha 通道,而这张图既不是 3 通道也不是 4 通道,无法自动补");
        }
        added_alpha = true;
    }

    const std::string before = size_of(img);
    Image out = img.trim_new();
    if (out.empty())
    {
        return tool_fail("裁边失败(整张图都是透明的,没有可保留的内容)");
    }

    if (!commit(out, t.out, e))
        return e;

    std::string msg = "已裁边 " + t.in + ": " + before + " -> " + size_of(out);
    if (before == size_of(out))
        msg += "(没有可裁的空白,尺寸未变)";
    msg += ",保存到 " + t.out;
    if (added_alpha)
        msg += "\n提示:原图没有 alpha,已自动补成 4 通道(alpha 全不透明)";
    return tool_ok(msg + lossy_note(t.out));
}

ToolResult ImageTool::image_remove_bg(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    Target t;
    if (!parse_target(j, t, e))
        return e;

    Image img;
    if (!load_image(t.in, img, e))
        return e;

    // 模型不在时直接说清楚,别让模型反复重试一个注定失败的调用
    const std::string model = Image::model_path();
    std::error_code ec;
    if (!fs::exists(encoding::to_path(model), ec))
    {
        return tool_fail("找不到去背景模型 " + model
                         + "(相对当前工作目录),请把 u2netp.onnx 放到该路径");
    }

    Image out = img.removeBackground_new();
    if (out.empty())
    {
        return tool_fail("去背景失败(模型加载失败或推理出错),原图未改动");
    }

    if (!commit(out, t.out, e))
        return e;

    return tool_ok("已去背景 " + t.in + " -> " + t.out + " (" + size_of(out)
                   + ", 4 通道,背景已透明)\n建议再调 recognize_image 确认抠图效果"
                   + lossy_note(t.out));
}

ToolResult ImageTool::image_stitch(const std::string& argument)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    // out_path 必填:拼出来是一张新图,没有"覆盖原图"这个默认值可言
    std::string out_path;
    if (!json_util::get_str(j, "out_path", out_path) || out_path.empty())
    {
        return tool_fail("缺少非空的字符串参数 out_path(图集是新文件,不会自动覆盖某张输入图)");
    }

    std::vector<FrameSpec> specs;
    if (!parse_frames(j, specs, e))
        return e;

    // ---- 逐帧读入,带矩形的先裁 ----
    std::vector<Image> frames;
    frames.reserve(specs.size());
    for (std::size_t i = 0; i < specs.size(); ++i)
    {
        const FrameSpec& s = specs[i];
        const std::string at = "frames[" + std::to_string(i) + "]";

        Image img;
        if (!img.load(s.path))
            return tool_fail(at + " 无法读取: " + s.path);

        if (s.has_rect)
        {
            if (s.x > img.width() || s.y > img.height() || s.w > img.width() - s.x
                || s.h > img.height() - s.y)
            {
                return tool_fail(at + " 的矩形超出图片范围(图片 " + size_of(img)
                                 + ",请求 x=" + std::to_string(s.x) + " y=" + std::to_string(s.y)
                                 + " w=" + std::to_string(s.w) + " h=" + std::to_string(s.h) + ")");
            }
            Image cropped = img.crop_new(s.x, s.y, s.w, s.h);
            if (cropped.empty())
                return tool_fail(at + " 裁剪失败");
            img = std::move(cropped);
        }
        frames.push_back(std::move(img));
    }

    const int n = static_cast<int>(frames.size());

    // ---- 通道数:没指定时,任一帧带 alpha 就用 4 ----
    int channels = 3;
    for (const auto& f : frames)
    {
        if (f.hasAlpha())
        {
            channels = 4;
            break;
        }
    }
    if (j.contains("channels"))
    {
        if (!json_util::get_int(j, "channels", channels))
            return tool_fail("参数 channels 必须是整数");
        if (channels != 3 && channels != 4)
            return tool_fail("参数 channels 只能是 3 或 4");
    }

    // ---- 单帧格子尺寸:没指定就取所有帧里最大的 ----
    int frame_w = 0;
    int frame_h = 0;
    if (!opt_int(j, "frame_width", frame_w, e))
        return e;
    if (!opt_int(j, "frame_height", frame_h, e))
        return e;
    if (frame_w <= 0 || frame_h <= 0)
    {
        int max_w = 1;
        int max_h = 1;
        for (const auto& f : frames)
        {
            max_w = std::max(max_w, f.width());
            max_h = std::max(max_h, f.height());
        }
        if (frame_w <= 0)
            frame_w = max_w;
        if (frame_h <= 0)
            frame_h = max_h;
    }
    if (frame_w > kMaxDim || frame_h > kMaxDim)
    {
        return tool_fail("单帧格子尺寸超过上限 " + std::to_string(kMaxDim) + "(请求 "
                         + std::to_string(frame_w) + "x" + std::to_string(frame_h) + ")");
    }

    // ---- 网格:行列只给一个就推另一个,都不给就取接近正方形的排布 ----
    int rows = 0;
    int cols = 0;
    if (!opt_int(j, "rows", rows, e))
        return e;
    if (!opt_int(j, "cols", cols, e))
        return e;
    if (rows < 0 || cols < 0)
        return tool_fail("参数 rows / cols 不能为负");

    if (rows == 0 && cols == 0)
    {
        cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
        rows = (n + cols - 1) / cols;
    }
    else if (rows == 0)
    {
        rows = (n + cols - 1) / cols;
    }
    else if (cols == 0)
    {
        cols = (n + rows - 1) / rows;
    }
    if (rows <= 0 || cols <= 0)
        return tool_fail("无法确定网格行列数");
    if (rows > 4096 || cols > 4096)
        return tool_fail("参数 rows / cols 超过上限 4096");
    if (rows * cols < n)
    {
        return tool_fail("网格放不下:rows*cols=" + std::to_string(rows * cols) + " 小于帧数 "
                         + std::to_string(n) + ",请调大 rows 或 cols");
    }

    const long long merged_w = static_cast<long long>(cols) * frame_w;
    const long long merged_h = static_cast<long long>(rows) * frame_h;
    if (merged_w > kMaxDim || merged_h > kMaxDim)
    {
        return tool_fail("拼出来的图集是 " + std::to_string(merged_w) + "x"
                         + std::to_string(merged_h) + ",超过单图上限 " + std::to_string(kMaxDim)
                         + ";请缩小单帧格子或减少行列");
    }

    // ---- 其余可调参数 ----
    float fill = 0.8f;
    float pivot_x = 0.5f;
    float pivot_y = 1.0f;  // 脚底中心:角色动画的默认锚点
    if (!opt_ratio(j, "fill_ratio", fill, e))
        return e;
    if (!opt_ratio(j, "pivot_x", pivot_x, e))
        return e;
    if (!opt_ratio(j, "pivot_y", pivot_y, e))
        return e;

    bool auto_trim = true;
    if (j.contains("auto_trim"))
    {
        auto it = j.find("auto_trim");
        if (!it->is_boolean())
            return tool_fail("参数 auto_trim 必须是 true 或 false");
        auto_trim = it->get<bool>();
    }

    // ---- 拼 ----
    ImageStitcher st(rows, cols, frame_w, frame_h, channels);
    if (!st.setFillRatio(fill))
        return tool_fail("参数 fill_ratio 非法");
    if (!st.setPivot(pivot_x, pivot_y))
        return tool_fail("参数 pivot_x / pivot_y 必须在 0 到 1 之间");
    st.setAutoTrim(auto_trim);

    for (int i = 0; i < n; ++i)
    {
        if (!st.addImage(frames[static_cast<std::size_t>(i)]))
        {
            return tool_fail("frames[" + std::to_string(i) + "] 加入图集失败(通道数不匹配)");
        }
    }

    if (!IO::ensure_parent_dir(out_path, e))
        return e;

    const std::string tmp = tmp_path_of(out_path);
    if (!st.stitch(tmp))
    {
        std::error_code ignored;
        fs::remove(encoding::to_path(tmp), ignored);
        return tool_fail("拼接失败(合并尺寸超限或写入临时文件失败)");
    }
    if (!promote(tmp, out_path, e))
        return e;

    std::string msg = "已拼接 " + std::to_string(n) + " 帧 -> " + out_path;
    msg += "\n网格: " + std::to_string(rows) + " 行 x " + std::to_string(cols) + " 列,单帧 "
           + std::to_string(frame_w) + "x" + std::to_string(frame_h) + ",输出 "
           + std::to_string(merged_w) + "x" + std::to_string(merged_h) + ", "
           + std::to_string(channels) + " 通道";
    msg += "\n对齐: pivot " + num(pivot_x) + ", " + num(pivot_y) + ",fill_ratio " + num(fill)
           + (auto_trim ? ",自动裁边开" : ",自动裁边关");

    const int empty_cells = rows * cols - n;
    if (empty_cells > 0)
    {
        msg += "\n提示:末尾有 " + std::to_string(empty_cells) + " 个空格子(已填背景色)";
    }
    return tool_ok(msg + lossy_note(out_path));
}
