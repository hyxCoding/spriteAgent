#include "tools/image_tool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <json.hpp>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "adapter/llm_types.hpp"
#include "common/base64.hpp"
#include "common/encoding.hpp"
#include "common/file_io.hpp"
#include "common/image_format.hpp"
#include "common/json_util.hpp"
#include "common/str_util.hpp"
#include "common/text.hpp"
#include "image/image.hpp"
#include "image/sprite.hpp"
#include "llm_client.hpp"
#include "tools/io_tools.hpp"
#include "tools/tool_context.hpp"

using json = nlohmann::json;

namespace
{

namespace fs = std::filesystem;

// 单图尺寸上限直接取 Image 的公开常量,不再自己抄一份 8192
constexpr long long kMaxDim = Image::MAX_IMAGE_DIMENSION;

// 一次能拼多少帧。和行列上限不是一回事,所以单独命名
constexpr std::size_t kMaxFrames = 4096;

// 网格单边的行列上限。真正的天花板是单图尺寸上限,这里只是挡住明显的乱填
constexpr int kMaxGridSide = 4096;

// ---------- 参数解析 ----------
// 辅助函数用 ToolResult& 回填失败原因(默认构造是 Ok),调用方统一写
// if (!helper(...)) return e; 失败文本不带 "错误:" 前缀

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
    if (it->size() > kMaxFrames)
    {
        e = tool_fail("frames 数量过多(上限 " + std::to_string(kMaxFrames) + ")");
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

// 原图坐标 -> 缩略图坐标。画框和给模型的文本共用,保证两边对得上
int preview_coord(int v, double ratio)
{
    return static_cast<int>(std::lround(static_cast<double>(v) * ratio));
}

// 把包围盒画成红框缩略图存到 path,给视觉模型看。
// 最长边夹在 [512, 768]:太小看不清碎块,太大既慢又费 token。
// 返回实际缩放比(0 = 失败):调用方得把包围盒坐标一并发给模型,模型才能把框和编号对上
double
save_bounds_preview(const Image& src, const std::vector<Rect>& bounds, const std::string& path)
{
    if (src.empty() || !src.hasAlpha())
        return 0.0;

    constexpr int kMinSide = 512;
    constexpr int kMaxSide = 768;
    const int side = std::max(src.width(), src.height());

    double factor = 1.0;
    if (side > kMaxSide)
        factor = static_cast<double>(kMaxSide) / static_cast<double>(side);
    else if (side < kMinSide)
        factor = static_cast<double>(kMinSide) / static_cast<double>(side);

    Image preview = src;  // 拷一份,不动入参
    if (factor != 1.0 && !preview.scale(static_cast<float>(factor), static_cast<float>(factor)))
        return 0.0;

    // 实际缩放比按缩放后的尺寸算,和 Image::scale 内部的取整保持一致
    const double ratio = static_cast<double>(preview.width()) / static_cast<double>(src.width());

    const int tw = preview.width();
    const int th = preview.height();
    const std::size_t w = static_cast<std::size_t>(tw);
    const std::size_t h = static_cast<std::size_t>(th);

    unsigned char* px = preview.mutableData();
    if (!px)
        return 0.0;

    // 透明部分铺白底:alpha=0 的直接变白,边缘按 alpha 混到白底上,最后统一置不透明 ——
    // 服务端怎么合成 alpha 不可控,自己铺一次,深色角色才不会糊成一片
    for (std::size_t i = 0; i < w * h; ++i)
    {
        const int a = px[i * 4 + 3];
        for (std::size_t c = 0; c < 3; ++c)
        {
            px[i * 4 + c] = static_cast<unsigned char>(
                (static_cast<int>(px[i * 4 + c]) * a + 255 * (255 - a)) / 255);
        }
        px[i * 4 + 3] = 255;
    }

    const auto put = [px, w, h](int x, int y, int r, int g, int b)
    {
        if (x < 0 || y < 0 || static_cast<std::size_t>(x) >= w || static_cast<std::size_t>(y) >= h)
        {
            return;
        }
        const std::size_t i = (static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)) * 4;
        px[i] = static_cast<unsigned char>(r);
        px[i + 1] = static_cast<unsigned char>(g);
        px[i + 2] = static_cast<unsigned char>(b);
    };

    // 2px 红框,坐标按 ratio 换算到缩略图
    const auto draw_frame = [&put, tw, th, ratio](const Rect& r)
    {
        const int x0 = std::max(0, preview_coord(r.x, ratio));
        const int y0 = std::max(0, preview_coord(r.y, ratio));
        const int x1 = std::min(tw - 1, preview_coord(r.x + r.w, ratio) - 1);
        const int y1 = std::min(th - 1, preview_coord(r.y + r.h, ratio) - 1);
        for (int x = x0; x <= x1; ++x)
        {
            put(x, y0, 220, 30, 30);
            put(x, y0 + 1, 220, 30, 30);
            put(x, y1, 220, 30, 30);
            put(x, y1 - 1, 220, 30, 30);
        }
        for (int y = y0; y <= y1; ++y)
        {
            put(x0, y, 220, 30, 30);
            put(x0 + 1, y, 220, 30, 30);
            put(x1, y, 220, 30, 30);
            put(x1 - 1, y, 220, 30, 30);
        }
    };

    for (const Rect& r : bounds)
        draw_frame(r);

    if (!preview.save(path))
        return 0.0;
    return ratio;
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

    // 图生图要把原图原样发出去,解码再编码既掉画质又慢
    auto bytes = file_io::read_all(path);
    if (!bytes)
        return tool_fail(bytes.err, bytes.detail);
    if (bytes.value.empty())
        return tool_fail("文件为空: " + path);

    // 单轮多模态：图片数据只走这一次请求，不写进对话上下文。
    // 上下文里留的是 path，想再看一次就再调一次本工具
    adapter::VisionRequest req;
    req.prompt = requirement;
    req.image_url =
        base64::data_url(image_format::mime_from_path(path), base64::encode(bytes.value));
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
            if (!image_format::is_supported_input(path))
            {
                return tool_fail("输入图 " + path + " 的格式不支持,只能是 png / jpg / jpeg / webp");
            }

            auto bytes = file_io::read_all(path);
            if (!bytes)
                return tool_fail(bytes.err, bytes.detail);
            if (bytes.value.empty())
                return tool_fail("输入图为空文件: " + path);

            adapter::ImageInput input;
            input.data = std::move(bytes.value);
            input.mime = image_format::mime_from_path(path);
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
    const std::string real = image_format::sniff(bytes);
    if (real.empty())
        return tool_fail("生图响应不是可识别的图片(png / jpg / webp)");

    if (!write_bytes_atomic(out_path, bytes, e))
        return e;

    std::string out = "已生成图片: " + out_path + "\n";
    if (!req.images.empty())
        out += "输入图: " + std::to_string(req.images.size()) + " 张\n";
    out += "文件大小: " + text::human_size(bytes.size()) + "\n";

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
    out += img.hasAlpha() ? "(含 alpha)\n" : "(无 alpha)\n";
    out += "格式: " + format_note(path) + "\n";

    const auto bytes = file_io::size(path);
    if (bytes >= 0)
        out += "文件大小: " + text::human_size(static_cast<std::size_t>(bytes)) + "\n";

    if (!out.empty() && out.back() == '\n')
        out.pop_back();
    return tool_ok(std::move(out));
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

    Image out = img;
    if (!out.crop(x, y, w, h))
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

    Image out = img;
    std::string how;
    bool ok = false;
    if (has_w)
    {
        int w = 0;
        int h = 0;
        if (!json_util::get_int(j, "w", w) || !json_util::get_int(j, "h", h))
            return tool_fail("w / h 必须是整数");
        if (w <= 0 || h <= 0)
            return tool_fail("w / h 必须大于 0");

        ok = out.resize(w, h);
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

        ok = out.scale(static_cast<float>(sx), static_cast<float>(sy));
        how = "按比例 " + num(sx) + "x" + num(sy);
    }

    if (!ok)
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

    // trim 靠 alpha 找内容边界,没有 alpha 就没有可裁的东西
    if (!img.hasAlpha())
        return tool_fail("裁边靠 alpha 找内容边界,这张图没有 alpha 通道");

    const std::string before = size_of(img);
    Image out = img;
    if (!out.trim())
    {
        return tool_fail("裁边失败(整张图都是透明的,没有可保留的内容)");
    }

    if (!commit(out, t.out, e))
        return e;

    std::string msg = "已裁边 " + t.in + ": " + before + " -> " + size_of(out);
    if (before == size_of(out))
        msg += "(没有可裁的空白,尺寸未变)";
    msg += ",保存到 " + t.out;
    return tool_ok(msg + lossy_note(t.out));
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

        // 图集固定 4 通道,不做转换
        if (!img.hasAlpha())
        {
            return tool_fail(at + " 是 " + std::to_string(img.channels())
                             + " 通道,没有 alpha;图集只接受 4 通道图");
        }

        if (s.has_rect)
        {
            if (s.x > img.width() || s.y > img.height() || s.w > img.width() - s.x
                || s.h > img.height() - s.y)
            {
                return tool_fail(at + " 的矩形超出图片范围(图片 " + size_of(img)
                                 + ",请求 x=" + std::to_string(s.x) + " y=" + std::to_string(s.y)
                                 + " w=" + std::to_string(s.w) + " h=" + std::to_string(s.h) + ")");
            }
            if (!img.crop(s.x, s.y, s.w, s.h))
                return tool_fail(at + " 裁剪失败");
        }
        frames.push_back(std::move(img));
    }

    const int n = static_cast<int>(frames.size());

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
    if (rows > kMaxGridSide || cols > kMaxGridSide)
    {
        return tool_fail("参数 rows / cols 超过上限 " + std::to_string(kMaxGridSide));
    }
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
    if (!IO::ensure_parent_dir(out_path, e))
        return e;

    // 先拼到临时文件再改名,拼失败时目标文件一个字节都没动
    const std::string tmp = tmp_path_of(out_path);
    if (!sprite::stitch(
            frames, tmp, rows, cols, frame_w, frame_h, fill, pivot_x, pivot_y, auto_trim))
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
           + std::to_string(merged_w) + "x" + std::to_string(merged_h) + ", 4 通道";
    msg += "\n对齐: pivot " + num(pivot_x) + ", " + num(pivot_y) + ",fill_ratio " + num(fill)
           + (auto_trim ? ",自动裁边开" : ",自动裁边关");

    const int empty_cells = rows * cols - n;
    if (empty_cells > 0)
    {
        msg += "\n提示:末尾有 " + std::to_string(empty_cells) + " 个空格子(已填背景色)";
    }
    return tool_ok(msg + lossy_note(out_path));
}

ToolResult ImageTool::image_register_bounds(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    Target t;
    if (!parse_target(j, t, e))
        return e;

    float fill = 0.8f;
    float pivot_x = 0.5f;
    float pivot_y = 1.0f;  // 脚底中心:角色动画的默认锚点
    if (!opt_ratio(j, "fill_ratio", fill, e))
        return e;
    if (!opt_ratio(j, "pivot_x", pivot_x, e))
        return e;
    if (!opt_ratio(j, "pivot_y", pivot_y, e))
        return e;

    Image img;
    if (!load_image(t.in, img, e))
        return e;

    // 分割靠 alpha,没有 alpha 的图一块都分不出来
    if (!img.hasAlpha())
    {
        return tool_fail("帧对齐靠 alpha 分割,这张图是 " + std::to_string(img.channels())
                         + " 通道,没有 alpha;需要 4 通道图");
    }

    // register_bounds 读哪个路径就写回哪个路径,所以先把要读的内容复制到临时文件,
    // 对齐成功后再原子替换目标 —— 失败时原图一个字节都没动
    if (!IO::ensure_parent_dir(t.out, e))
        return e;
    const std::string tmp = tmp_path_of(t.out);
    {
        std::error_code ec;
        fs::copy_file(encoding::to_path(t.in),
                      encoding::to_path(tmp),
                      fs::copy_options::overwrite_existing,
                      ec);
        if (ec)
        {
            e = tool_fail("无法创建临时文件 " + tmp + ": " + ec.message());
            return e;
        }
    }

    // alpha 会把一个角色拆成多块(分离的手臂、披风、影子),让视觉模型判断哪些其实是一帧。
    // 用红框缩略图 + 坐标列表提问,模型只回 JSON 分组;任何一步失败都保留原始包围盒继续拼
    std::string merge_note;
    int merged = 0;
    const auto merge =
        [&ctx, &tmp, &merge_note, &merged](const Image& src, std::vector<Rect>& bounds)
    {
        const int before = static_cast<int>(bounds.size());
        merged = before;
        if (before < 2)
            return;  // 只有一块,没什么可合并的

        if (ctx.vision_client.config.model.empty())
        {
            merge_note = "未配置视觉模型,跳过包围盒合并";
            return;
        }

        const std::string shot = tmp + ".bounds.png";
        const double ratio = save_bounds_preview(src, bounds, shot);
        if (ratio <= 0.0)
        {
            merge_note = "生成标注缩略图失败,跳过包围盒合并";
            return;
        }

        // 图上的红框和文本里的编号靠位置对应。坐标先换算到缩略图,省得模型自己做除法
        std::string list;
        for (std::size_t i = 0; i < bounds.size(); ++i)
        {
            const Rect& r = bounds[i];
            list += std::to_string(i) + ": x=" + std::to_string(preview_coord(r.x, ratio))
                    + " y=" + std::to_string(preview_coord(r.y, ratio))
                    + " w=" + std::to_string(std::max(1, preview_coord(r.w, ratio)))
                    + " h=" + std::to_string(std::max(1, preview_coord(r.h, ratio))) + "\n";
        }

        json ask;
        ask["path"] = shot;
        ask["requirement"] =
            "这张图是从一张精灵图里按像素连通区域自动分割的结果,红色矩形框标出了每一块。\n"
            "每个框的编号和位置(单位:图中像素):\n"
            + list
            + "同一个角色常被拆成多块(比如身体和分离的部分特效),"
              "请判断哪些编号其实属于同一帧。\n"
              "只输出 JSON,不要解释,格式:{\"merge\":[[0,2],[1],[3,4]]}\n"
              "每个编号必须且只能出现一次;单独成一帧的组里只放一个编号。";

        const ToolResult resp = ImageTool::recognize_image(ask.dump(), ctx);

        std::error_code ignored;
        fs::remove(encoding::to_path(shot), ignored);  // 临时图不管成败都删掉

        if (!resp)
        {
            merge_note = "视觉模型调用失败(" + resp.detail + "),跳过包围盒合并";
            return;
        }

        // 模型可能带 ```json 围栏或前后解释,只取最外层那一对花括号
        const std::string& answer = resp.value;
        const auto lb = answer.find('{');
        const auto rb = answer.rfind('}');
        if (lb == std::string::npos || rb == std::string::npos || rb < lb)
        {
            merge_note = "视觉模型没有返回 JSON,跳过包围盒合并";
            return;
        }

        const json parsed = json::parse(answer.substr(lb, rb - lb + 1), nullptr, false);
        if (!parsed.is_object() || !parsed.contains("merge") || !parsed["merge"].is_array())
        {
            merge_note = "视觉模型返回的分组格式不对,跳过包围盒合并";
            return;
        }

        const std::size_t n = bounds.size();
        std::vector<int> group(n, -1);  // 下标 -> 组号
        std::vector<std::vector<int>> groups;

        for (const auto& g : parsed["merge"])
        {
            if (!g.is_array())
                continue;

            std::vector<int> members;
            for (const auto& v : g)
            {
                if (!v.is_number_integer())
                    continue;
                const int idx = v.get<int>();
                if (idx < 0 || static_cast<std::size_t>(idx) >= n)
                    continue;
                const std::size_t k = static_cast<std::size_t>(idx);
                if (group[k] != -1)
                    continue;  // 同一个编号出现两次,后面那次丢掉
                group[k] = static_cast<int>(groups.size());
                members.push_back(idx);
            }
            if (!members.empty())
                groups.push_back(std::move(members));
        }

        // 模型没提到的编号各自成一组
        for (std::size_t i = 0; i < n; ++i)
        {
            if (group[i] != -1)
                continue;
            group[i] = static_cast<int>(groups.size());
            groups.push_back({static_cast<int>(i)});
        }

        // 按组内最小下标的位置输出,保持原来从上到下、从左到右的顺序
        std::vector<Rect> next;
        std::vector<bool> placed(groups.size(), false);
        next.reserve(groups.size());
        for (std::size_t i = 0; i < n; ++i)
        {
            const std::size_t g = static_cast<std::size_t>(group[i]);
            if (placed[g])
                continue;
            placed[g] = true;

            Rect u = bounds[i];
            for (const int m : groups[g])
            {
                const Rect& r = bounds[static_cast<std::size_t>(m)];
                const int x0 = std::min(u.x, r.x);
                const int y0 = std::min(u.y, r.y);
                const int x1 = std::max(u.x + u.w, r.x + r.w);
                const int y1 = std::max(u.y + u.h, r.y + r.h);
                u = Rect{x0, y0, x1 - x0, y1 - y0};
            }
            next.push_back(u);
        }

        if (next.empty())
            return;

        bounds = std::move(next);
        merged = static_cast<int>(bounds.size());
        if (merged != before)
        {
            merge_note = "视觉模型把 " + std::to_string(before) + " 个包围盒合并成 "
                         + std::to_string(merged) + " 个";
        }
    };

    if (!sprite::register_bounds(tmp, fill, pivot_x, pivot_y, merge))
    {
        std::error_code ignored;
        fs::remove(encoding::to_path(tmp), ignored);
        return tool_fail("帧对齐失败(alpha 分割不出内容、拼接超出尺寸上限,或写入失败)");
    }
    if (!promote(tmp, t.out, e))
        return e;

    // 顺手读回来报个尺寸。读不出来不算失败 —— 文件已经写好了
    Image out;
    const std::string after = out.load(t.out) ? size_of(out) : std::string("未知");

    std::string msg = "已对齐 " + std::to_string(merged) + " 帧: " + t.in + " (" + size_of(img)
                      + ") -> " + t.out + " (" + after + ")";
    msg += "\n对齐: pivot " + num(pivot_x) + ", " + num(pivot_y) + ",fill_ratio " + num(fill);
    if (!merge_note.empty())
        msg += "\n" + merge_note;
    return tool_ok(msg + lossy_note(t.out));
}
