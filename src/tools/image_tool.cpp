#include "tools/image_tool.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "adapter/llm_types.hpp"
#include "common/base64.hpp"
#include "common/encoding.hpp"
#include "common/file_io.hpp"
#include "common/image_format.hpp"
#include "common/json_util.hpp"
#include "common/log.hpp"
#include "common/text.hpp"
#include "image/image.hpp"
#include "image/sprite.hpp"
#include "index/file_index.hpp"
#include "llm_client.hpp"
#include "tools/tool_context.hpp"

using json = nlohmann::json;

namespace
{

constexpr long long kMaxDim = Image::MAX_IMAGE_DIMENSION;
constexpr std::size_t kMaxFrames = 99;
constexpr int kMaxGridSide = 4096;

// ---------- 参数解析 ----------
// 每个 helper 只做一件事,失败原因写进 ToolResult,调用方 if (!helper(...)) return e;
bool parse_object(const std::string& argument, json& j, ToolResult& e)
{
    if (json_util::as_object(argument, j))
        return true;
    e = tool_fail("参数不是合法的 JSON 对象");
    return false;
}

// 图片参数只有 id
bool parse_id(const json& j, std::string& id, ToolResult& e)
{
    if (!json_util::get_str(j, "id", id) || id.empty())
    {
        e = tool_fail("缺少非空的字符串参数 id(图片索引 ID,用 index_list 查)");
        return false;
    }
    return true;
}

// 索引 id 数组,拼接的帧列表和生图的输入图都用它
bool parse_id_array(const json& j, const char* key, std::vector<std::string>& out, ToolResult& e)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array())
    {
        e = tool_fail(std::string("缺少数组参数 ") + key);
        return false;
    }
    if (it->empty())
    {
        e = tool_fail(std::string(key) + " 不能为空");
        return false;
    }
    if (it->size() > kMaxFrames)
    {
        e = tool_fail(std::string(key) + " 数量过多(上限 " + std::to_string(kMaxFrames) + ")");
        return false;
    }

    for (std::size_t i = 0; i < it->size(); ++i)
    {
        const auto& item = (*it)[i];
        if (!item.is_string() || item.get_ref<const std::string&>().empty())
        {
            e = tool_fail(std::string(key) + "[" + std::to_string(i) + "] 必须是非空的索引 id");
            return false;
        }
        out.push_back(item.get<std::string>());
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

// ---------- 索引 ----------

// id -> 路径。索引没启用时统一报同一句
bool locate_id(const ToolContext& ctx,
               const std::string& id,
               file_index::Located& out,
               ToolResult& e)
{
    if (ctx.index == nullptr || !ctx.index->is_open())
    {
        e = tool_fail("工作目录索引未启用");
        return false;
    }

    auto r = ctx.index->locate(id);
    if (!r)
    {
        e = tool_fail(r.detail);
        return false;
    }
    out = std::move(r.value);
    return true;
}

// 输出文件名,不带路径
bool parse_name(const json& j, std::string& out, ToolResult& e)
{
    if (!json_util::get_str(j, "name", out) || out.empty())
    {
        e = tool_fail("缺少非空的字符串参数 name(输出文件名,例如 hero_atlas,不用写 .png)");
        return false;
    }
    return true;
}

// 写盘前登记,拿到 id 和落点
bool register_new(const std::string& name,
                  const ToolContext& ctx,
                  file_index::Slot& out,
                  ToolResult& e)
{
    if (ctx.index == nullptr || !ctx.index->is_open())
    {
        e = tool_fail("工作目录索引未启用");
        return false;
    }

    auto r = ctx.index->register_image(name);
    if (!r)
    {
        e = tool_fail(r.detail);
        return false;
    }
    out = std::move(r.value);
    return true;
}

// 写完盘刷新索引里的宽高。失败不阻断,下一轮扫描会补上
void refresh_size(const ToolContext& ctx, const std::string& id)
{
    if (auto r = ctx.index->update_size(id); !r)
        logging::warn("[索引] 刷新尺寸失败 " + id + ": " + r.detail);
}

std::string size_of(const Image& img)
{
    return std::to_string(img.width()) + "x" + std::to_string(img.height());
}

bool load_image(const std::string& path, Image& img, ToolResult& e)
{
    if (!img.load(path))
    {
        e = tool_fail("无法读取图片(文件不存在,或文件头不是 png): " + path);
        return false;
    }
    return true;
}

// 建好父目录,把 file_io 的错误串包成 ToolResult
bool ensure_parent(const std::string& path, ToolResult& e)
{
    std::string err;
    if (file_io::ensure_parent_dir(path, err))
        return true;
    e = tool_fail(err);
    return false;
}

// 写盘唯一出口:建目录 -> 编码。直接写目标文件,中途失败会留半截
bool commit(const Image& img, const std::string& out, ToolResult& e)
{
    if (!ensure_parent(out, e))
        return false;

    if (!img.save(out))
    {
        e = tool_fail("写入失败: " + out);
        return false;
    }
    return true;
}

// 原样写字节。生成的图片是服务端已经编好的,解码再编码只会掉画质
bool write_bytes(const std::string& out, const std::string& bytes, ToolResult& e)
{
    if (!ensure_parent(out, e))
        return false;

    std::ofstream f(encoding::to_path(out), std::ios::binary | std::ios::trunc);
    if (!f)
    {
        e = tool_fail("无法创建文件: " + out);
        return false;
    }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    f.close();
    if (!f)
    {
        e = tool_fail("写入失败: " + out);
        return false;
    }
    return true;
}

// 识图的实际实现。split_frames 的包围盒合并直接传临时预览图,那张图不在索引里
ToolResult
recognize_path(const std::string& path, const std::string& requirement, const ToolContext& ctx)
{
    // 客户端是值,"模型名都没填"就是没配
    if (ctx.vision_client.config.model.empty())
        return tool_fail("视觉模型的客户端未配置");

    auto bytes = file_io::read_all(path);
    if (!bytes)
        return tool_fail(bytes.err, bytes.detail);

    // 单轮多模态:图片数据只走这一次请求,不写进对话上下文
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

// 原图坐标 -> 缩略图坐标。画框和给模型的文本共用,保证两边对得上
int preview_coord(int v, double ratio)
{
    return static_cast<int>(std::lround(static_cast<double>(v) * ratio));
}

// 把包围盒画成红框缩略图。最长边夹在 [512, 768],太小看不清,太大费 token。
// 返回实际缩放比(0 = 失败),调用方按它换算坐标
double
save_bounds_preview(const Image& src, const std::vector<Rect>& bounds, const std::string& path)
{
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

    // 铺白底:按 alpha 混到白色,最后统一置不透明。服务端怎么合成 alpha 不可控,
    // 自己铺一次,深色角色才不会糊成一片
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

    // 坐标按 ratio 换算到缩略图
    const auto draw_frame = [&put, tw, th, ratio](const Rect& r)
    {
        const int px = 3;
        const int x0 = std::max(0, preview_coord(r.x, ratio));
        const int y0 = std::max(0, preview_coord(r.y, ratio));
        const int x1 = std::min(tw - 1, preview_coord(r.x + r.w, ratio) - 1);
        const int y1 = std::min(th - 1, preview_coord(r.y + r.h, ratio) - 1);
        for (int i = 1; i <= px; ++i)
        {
            for (int x = x0 - i; x <= x1 + i; ++x)
            {
                put(x, y0 - i, 220, 30, 30);
                put(x, y1 + i, 220, 30, 30);
            }

            for (int y = y0 - i; y <= y1 + i; ++y)
            {
                put(x0 - i, y, 220, 30, 30);
                put(x1 + i, y, 220, 30, 30);
            }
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
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string id;
    if (!parse_id(j, id, e))
        return e;

    std::string requirement;
    if (!json_util::get_str(j, "requirement", requirement))
        return tool_fail("缺少字符串参数 requirement");
    if (requirement.empty())
        return tool_fail("requirement 为空");

    file_index::Located at;
    if (!locate_id(ctx, id, at, e))
        return e;

    return recognize_path(at.abs_path, requirement, ctx);
}

ToolResult ImageTool::generate_image(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string prompt;
    if (!json_util::get_str(j, "prompt", prompt))
        return tool_fail("缺少字符串参数 prompt");
    if (prompt.empty())
        return tool_fail("prompt 为空");

    std::string out_name;
    if (!parse_name(j, out_name, e))
        return e;

    if (ctx.image_gen_client.config.model.empty())
    {
        return tool_fail("生图模型的客户端未配置");
    }

    LLMClient client = ctx.image_gen_client;  // 拷一份,不跟主代理共用同一个对象

    // 输入图(可选):给了就是图生图。上限 3 张
    constexpr std::size_t kMaxInputImages = 3;
    std::vector<adapter::ImageInput> inputs;

    const auto ids_it = j.find("image_ids");
    if (ids_it != j.end() && !ids_it->is_null())
    {
        if (!ids_it->is_array())
            return tool_fail("image_ids 必须是索引 id 数组");

        if (ids_it->size() > kMaxInputImages)
        {
            return tool_fail("image_ids 最多 " + std::to_string(kMaxInputImages) + " 张,当前给了 "
                             + std::to_string(ids_it->size()) + " 张");
        }

        for (const auto& item : *ids_it)
        {
            if (!item.is_string() || item.get_ref<const std::string&>().empty())
                return tool_fail("image_ids 里必须全是非空的索引 id");

            const std::string id = item.get<std::string>();

            file_index::Located at;
            if (!locate_id(ctx, id, at, e))
                return tool_fail("输入图 " + id + ": " + e.detail);

            auto bytes = file_io::read_all(at.abs_path);
            if (!bytes)
                return tool_fail(bytes.err, bytes.detail);

            adapter::ImageInput input;
            input.data = std::move(bytes.value);
            input.mime = image_format::mime_from_path(at.abs_path);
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

    if (res.value.image.empty())
    {
        return tool_fail("生图响应里没有图片");
    }

    // 适配层已经把 url 下载成字节或把 base64 解好码,这里是能直接落盘的内容
    std::string bytes = std::move(res.value.image);

    // 写盘三连:登记拿 id 和落点 -> 写 -> 把宽高补进索引
    file_index::Slot slot;
    if (!register_new(out_name, ctx, slot, e))
        return e;

    if (!write_bytes(slot.abs_path, bytes, e))
        return e;

    refresh_size(ctx, slot.id);

    std::string out = "已生成图片: " + slot.id + "\n";
    if (!req.images.empty())
        out += "输入图: " + std::to_string(req.images.size()) + " 张\n";
    out += "文件大小: " + text::human_size(bytes.size()) + "\n";

    // 顺手读回来报个尺寸,读不出来不算失败
    int w = 0;
    int h = 0;
    if (Image::read_size(slot.abs_path, w, h))
        out += "尺寸: " + std::to_string(w) + "x" + std::to_string(h) + "\n";
    return tool_ok(std::move(out));
}

// ---------------- 图像编辑 ----------------

ToolResult ImageTool::image_resize(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string id;
    if (!parse_id(j, id, e))
        return e;

    int w = 0;
    int h = 0;
    if (!json_util::get_int(j, "w", w) || !json_util::get_int(j, "h", h))
        return tool_fail("w / h 必须是整数,且两个都要给");
    if (w <= 0 || h <= 0)
        return tool_fail("w / h 必须大于 0");

    if (!j.contains("scale") || !j["scale"].is_boolean())
        return tool_fail("缺少布尔参数 scale:true 表示 w/h 是百分比,false 表示目标像素");
    const bool by_ratio = j["scale"].get<bool>();

    file_index::Located at;
    if (!locate_id(ctx, id, at, e))
        return e;

    Image img;
    if (!load_image(at.abs_path, img, e))
        return e;

    const std::string before = size_of(img);
    std::string how;
    bool ok = false;
    if (by_ratio)
    {
        ok = img.scale(static_cast<float>(w) / 100.0f, static_cast<float>(h) / 100.0f);
        how = "按比例 " + std::to_string(w) + "% x " + std::to_string(h) + "%";
    }
    else
    {
        ok = img.resize(w, h);
        how = "固定尺寸";
    }

    if (!ok)
        return tool_fail("缩放失败(结果尺寸需要落在 1-8192 之间)");
    if (!commit(img, at.abs_path, e))
        return e;

    refresh_size(ctx, id);

    return tool_ok("已缩放 " + id + ": " + before + " -> " + size_of(img) + " (" + how
                   + ",最近邻插值)");
}

ToolResult ImageTool::image_trim(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string id;
    if (!parse_id(j, id, e))
        return e;

    file_index::Located at;
    if (!locate_id(ctx, id, at, e))
        return e;

    Image img;
    if (!load_image(at.abs_path, img, e))
        return e;

    const std::string before = size_of(img);
    if (!img.trim())
    {
        return tool_fail("裁边失败(整张图都是透明的,没有可保留的内容)");
    }

    if (!commit(img, at.abs_path, e))
        return e;

    refresh_size(ctx, id);

    std::string msg = "已裁边 " + id + ": " + before + " -> " + size_of(img);
    if (before == size_of(img))
        msg += "(没有可裁的空白,尺寸未变)";
    return tool_ok(msg);
}

ToolResult ImageTool::image_stitch(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    // 拼出来是一张新图,name 必填
    std::string out_name;
    if (!parse_name(j, out_name, e))
        return e;

    std::vector<std::string> ids;
    if (!parse_id_array(j, "frame_ids", ids, e))
        return e;

    // ---- 逐帧读入 ----
    std::vector<Image> frames;
    frames.reserve(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const std::string at = "frame_ids[" + std::to_string(i) + "]";

        file_index::Located loc;
        if (!locate_id(ctx, ids[i], loc, e))
            return tool_fail(at + " " + e.detail);

        Image img;
        if (!load_image(loc.abs_path, img, e))
            return tool_fail(at + " " + e.detail);

        frames.push_back(std::move(img));
    }

    const int n = static_cast<int>(frames.size());

    // ---- 单帧格子尺寸取最大的,帧不缩放 ----
    int frame_w = 1;
    int frame_h = 1;
    for (const auto& f : frames)
    {
        frame_w = std::max(frame_w, f.width());
        frame_h = std::max(frame_h, f.height());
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
    bool auto_trim = true;
    if (j.contains("auto_trim"))
    {
        auto it = j.find("auto_trim");
        if (!it->is_boolean())
            return tool_fail("参数 auto_trim 必须是 true 或 false");
        auto_trim = it->get<bool>();
    }

    // ---- 拼 ----
    file_index::Slot slot;
    if (!register_new(out_name, ctx, slot, e))
        return e;

    if (!ensure_parent(slot.abs_path, e))
        return e;

    if (!sprite::stitch(frames, slot.abs_path, rows, cols, auto_trim))
        return tool_fail("拼接失败(合并尺寸超限或写入失败)");

    refresh_size(ctx, slot.id);

    std::string msg = "已拼接 " + std::to_string(n) + " 帧 -> " + slot.id;
    msg += "\n网格: " + std::to_string(rows) + " 行 x " + std::to_string(cols) + " 列,单帧 "
           + std::to_string(frame_w) + "x" + std::to_string(frame_h) + ",输出 "
           + std::to_string(merged_w) + "x" + std::to_string(merged_h);
    msg += "\n对齐: 原尺寸居中";
    msg += auto_trim ? ",自动裁边开" : ",自动裁边关";
    return tool_ok(msg);
}

ToolResult ImageTool::image_split_frames(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string id;
    if (!parse_id(j, id, e))
        return e;

    file_index::Located at;
    if (!locate_id(ctx, id, at, e))
        return e;

    Image img;
    if (!load_image(at.abs_path, img, e))
        return e;

    // 标注预览图只给视觉模型看,不登记也不删,留在 .spriteAgent/temp_/ 里方便回看
    const std::string preview_path = ctx.index->temp_preview_path(id);
    if (!ensure_parent(preview_path, e))
        return e;

    // alpha 会把一个角色拆成多块(手臂、披风、影子),让视觉模型判断哪些是一帧。
    // 用红框缩略图 + 坐标列表提问,模型只回 JSON 分组;任何一步失败都保留原包围盒
    std::string merge_note;
    const auto merge =
        [&ctx, &preview_path, &merge_note](const Image& src, std::vector<Rect>& bounds)
    {
        if (static_cast<int>(bounds.size()) < 2)
            return;

        if (ctx.vision_client.config.model.empty())
        {
            merge_note = "未配置视觉模型,跳过包围盒合并";
            return;
        }

        const double ratio = save_bounds_preview(src, bounds, preview_path);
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

        const std::string requirement =
            "这张图是从一张精灵图里按像素连通区域自动分割的结果,红色矩形框标出了每一块。\n"
            "每个框的编号和位置(单位:图中像素):\n"
            + list
            + "同一个角色常被拆成多块(比如身体和分离的部分特效),"
              "请判断哪些编号其实属于同一帧。\n"
              "只输出 JSON,不要解释,格式:{\"merge\":[[0,2],[1],[3,4]]}\n"
              "每个编号必须且只能出现一次;单独成一帧的组里只放一个编号。";

        const ToolResult resp = recognize_path(preview_path, requirement, ctx);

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

        bounds = std::move(next);
    };

    // ---- 拆帧:算法层只算不写盘 ----
    std::vector<Image> frames;
    int rows = 0;
    int cols = 0;
    if (!sprite::split_frames(img, merge, frames, rows, cols))
    {
        return tool_fail("拆帧失败(整张图都是透明的,或 alpha 分割不出内容)");
    }

    const int n = static_cast<int>(frames.size());

    // 名字和落点都由索引给,这里只按顺序写
    auto slots = ctx.index->register_frames(id, n);
    if (!slots)
        return tool_fail(slots.detail);

    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        if (!commit(frames[i], slots.value[i].abs_path, e))
            return e;

        refresh_size(ctx, slots.value[i].id);
    }

    std::string msg = "已拆出 " + std::to_string(n) + " 帧: " + id + " (" + size_of(img) + ")";

    msg += "\n索引: " + slots.value.front().id + "~" + slots.value.back().id + " 等共 "
           + std::to_string(slots.value.size()) + " 个";
    if (!merge_note.empty())
        msg += "\n" + merge_note;
    return tool_ok(msg);
}
