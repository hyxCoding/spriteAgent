#include "tools/image_tool.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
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

// ---------- 参数解析 ----------
// 每个 helper 只做一件事,失败原因写进 ToolResult,调用方 if (!helper(...)) return e;
bool parse_object(const std::string& argument, json& j, ToolResult& e)
{
    if (json_util::as_object(argument, j))
        return true;
    e = tool_fail("参数不是合法的 JSON 对象");
    return false;
}

// 索引 id 参数:普通图片或帧集都算索引
bool parse_id(const json& j, std::string& id, ToolResult& e)
{
    if (!json_util::get_str(j, "id", id) || id.empty())
    {
        e = tool_fail("缺少非空的字符串参数 id(索引 ID)");
        return false;
    }
    return true;
}

// 索引 id 数组,生图的输入图用它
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

bool load_frame_set(const ToolContext& ctx,
                    const std::string& id,
                    file_index::FrameSet& out,
                    ToolResult& e)
{
    if (ctx.index == nullptr || !ctx.index->is_open())
    {
        e = tool_fail("工作目录索引未启用");
        return false;
    }

    auto r = ctx.index->load_frame_set(id);
    if (!r)
    {
        e = tool_fail(r.err, r.detail);
        return false;
    }
    out = std::move(r.value);
    return true;
}

bool load_frame_set_images(const file_index::FrameSet& fs,
                           std::vector<Image>& frames,
                           ToolResult& e)
{
    frames.clear();
    frames.reserve(fs.frames.size());
    for (const auto& f : fs.frames)
    {
        Image img;
        if (!load_image(f.abs_path, img, e))
            return false;
        frames.push_back(std::move(img));
    }
    return true;
}

bool normalize_offsets(const file_index::FrameSet& fs,
                       const std::vector<std::pair<long long, long long>>& raw,
                       int& canvas_w,
                       int& canvas_h,
                       std::vector<std::pair<int, int>>& out,
                       std::string& err)
{
    const std::size_t n = fs.frames.size();

    long long min_x = raw[0].first;
    long long min_y = raw[0].second;
    long long max_x = raw[0].first + fs.frames[0].width;
    long long max_y = raw[0].second + fs.frames[0].height;
    for (std::size_t i = 1; i < n; ++i)
    {
        min_x = std::min(min_x, raw[i].first);
        min_y = std::min(min_y, raw[i].second);
        max_x = std::max(max_x, raw[i].first + fs.frames[i].width);
        max_y = std::max(max_y, raw[i].second + fs.frames[i].height);
    }

    const long long new_w = max_x - min_x;
    const long long new_h = max_y - min_y;

    if (new_w > Image::MAX_IMAGE_DIMENSION || new_h > Image::MAX_IMAGE_DIMENSION)
    {
        err = "偏移调整后画布 " + std::to_string(new_w) + "x" + std::to_string(new_h)
              + " 超过单图上限 " + std::to_string(Image::MAX_IMAGE_DIMENSION);
        return false;
    }

    canvas_w = static_cast<int>(new_w);
    canvas_h = static_cast<int>(new_h);
    out.resize(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        out[i] = {static_cast<int>(raw[i].first - min_x), static_cast<int>(raw[i].second - min_y)};
    }
    return true;
}

bool clear_old_frames(const std::string& abs_dir, ToolResult& e)
{
    namespace fs = std::filesystem;
    const fs::path dir = encoding::to_path(abs_dir);
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    if (ec)
    {
        e = tool_fail("无法读取帧目录: " + abs_dir);
        return false;
    }

    const fs::directory_iterator end;
    while (it != end)
    {
        ec.clear();
        if (it->is_regular_file(ec))
        {
            const std::string name = encoding::path_to_utf8(it->path().filename());
            if (image_format::is_png_path(name))
            {
                fs::remove(it->path(), ec);
                if (ec)
                {
                    e = tool_fail("清理旧帧失败: " + name);
                    return false;
                }
            }
        }
        it.increment(ec);
        if (ec)
        {
            e = tool_fail("遍历帧目录失败: " + abs_dir);
            return false;
        }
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

// 原图坐标 -> 缩略图坐标,给视觉模型报框位置用
int preview_coord(int v, double scale)
{
    return static_cast<int>(std::lround(static_cast<double>(v) * scale));
}

// 所有预览图共用同一缩放规则.
Image scale_preview(const Image& src, double* scale_x = nullptr, double* scale_y = nullptr)
{
    constexpr int kMinSide = 768;
    constexpr int kMaxSide = 1024;
    if (src.empty())
        return {};

    const int side = std::max(src.width(), src.height());
    double factor = 1.0;
    if (side > kMaxSide)
        factor = static_cast<double>(kMaxSide) / static_cast<double>(side);
    else if (side < kMinSide)
        factor = static_cast<double>(kMinSide) / static_cast<double>(side);

    const int tw =
        std::max(1, static_cast<int>(std::lround(static_cast<double>(src.width()) * factor)));
    const int th =
        std::max(1, static_cast<int>(std::lround(static_cast<double>(src.height()) * factor)));

    Image out = src;
    if ((out.width() != tw || out.height() != th) && !out.resize(tw, th))
        return {};
    if (scale_x)
        *scale_x = static_cast<double>(tw) / static_cast<double>(src.width());
    if (scale_y)
        *scale_y = static_cast<double>(th) / static_cast<double>(src.height());
    return out;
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
    if (ids_it != j.end() && !ids_it->is_null() && !(ids_it->is_array() && ids_it->empty()))
    {
        std::vector<std::string> ids;
        if (!parse_id_array(j, "image_ids", ids, e))
            return e;
        if (ids.size() > kMaxInputImages)
        {
            return tool_fail("image_ids 最多 " + std::to_string(kMaxInputImages) + " 张,当前给了 "
                             + std::to_string(ids.size()) + " 张");
        }

        for (const std::string& id : ids)
        {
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

    std::string id;
    if (!parse_id(j, id, e))
        return e;

    file_index::FrameSet fs;
    if (!load_frame_set(ctx, id, fs, e))
        return e;

    std::vector<Image> frames;
    if (!load_frame_set_images(fs, frames, e))
        return e;

    const int n = static_cast<int>(frames.size());
    const int rows = fs.info.rows;
    const int cols = fs.info.cols;

    const int cell_w = fs.info.canvas_w;
    const int cell_h = fs.info.canvas_h;
    const long long merged_w = static_cast<long long>(cols) * cell_w;
    const long long merged_h = static_cast<long long>(rows) * cell_h;
    if (merged_w > kMaxDim || merged_h > kMaxDim)
    {
        return tool_fail("帧集拼出的图集是 " + std::to_string(merged_w) + "x"
                         + std::to_string(merged_h) + ",超过单图上限 " + std::to_string(kMaxDim));
    }

    // ---- 拼 ----
    file_index::Slot slot;
    if (!register_new(out_name, ctx, slot, e))
        return e;

    if (!ensure_parent(slot.abs_path, e))
        return e;

    if (!sprite::stitch(frames, fs.info.offsets, cell_w, cell_h, rows, cols, slot.abs_path))
        return tool_fail("拼接失败(尺寸超限或写入失败)");

    refresh_size(ctx, slot.id);

    std::string msg = "已拼接 " + std::to_string(n) + " 帧 -> " + slot.id;
    msg += "\n网格: " + std::to_string(rows) + " 行 x " + std::to_string(cols) + " 列,单帧 "
           + std::to_string(cell_w) + "x" + std::to_string(cell_h) + ",输出 "
           + std::to_string(merged_w) + "x" + std::to_string(merged_h);
    msg += "\n对齐: 按帧集偏移";
    return tool_ok(msg);
}

ToolResult ImageTool::image_compare_frames(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string id;
    if (!parse_id(j, id, e))
        return e;

    if (!j.contains("mode"))
        return tool_fail("缺少字符串参数 mode");
    std::string mode;
    if (!json_util::get_str(j, "mode", mode))
        return tool_fail("参数 mode 必须是字符串");
    if (mode != "prev" && mode != "first")
        return tool_fail("参数 mode 只能是 prev 或 first");
    const bool compare_first = mode == "first";

    file_index::FrameSet fs;
    if (!load_frame_set(ctx, id, fs, e))
        return e;

    const int n = fs.info.frame_count;
    if (n == 1)
        return tool_ok("帧集 " + id + " 只有 1 帧,无需对齐");

    std::vector<Image> frames;
    if (!load_frame_set_images(fs, frames, e))
        return e;

    const int rows = fs.info.rows;
    const int cols = fs.info.cols;

    Image full;
    std::string hint;
    if (!sprite::make_align_preview(frames,
                                    fs.info.offsets,
                                    fs.info.canvas_w,
                                    fs.info.canvas_h,
                                    rows,
                                    cols,
                                    compare_first,
                                    hint,
                                    full))
    {
        return tool_fail("生成帧叠加预览图失败(画布/网格超限)");
    }

    const Image preview = scale_preview(full);
    if (preview.empty())
        return tool_fail("生成帧叠加预览图失败(预览缩放失败)");

    const std::string overlay_path = ctx.index->temp_preview_path(id + "_overlay");
    if (!commit(preview, overlay_path, e))
        return e;

    return tool_ok("帧集 " + id + " 帧间重叠比例:\n" + hint);
}

ToolResult ImageTool::image_adjust_frames(const std::string& argument, const ToolContext& ctx)
{
    json j;
    ToolResult e;
    if (!parse_object(argument, j, e))
        return e;

    std::string id;
    if (!parse_id(j, id, e))
        return e;

    file_index::FrameSet fs;
    if (!load_frame_set(ctx, id, fs, e))
        return e;

    const auto it = j.find("adjustments");
    if (it == j.end() || !it->is_array() || it->empty())
        return tool_fail("缺少非空数组参数 adjustments");

    const int n = fs.info.frame_count;
    std::vector<std::pair<long long, long long>> raw(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
    {
        raw[static_cast<std::size_t>(i)] = {fs.info.offsets[static_cast<std::size_t>(i)].first,
                                            fs.info.offsets[static_cast<std::size_t>(i)].second};
    }

    for (std::size_t k = 0; k < it->size(); ++k)
    {
        const auto& item = (*it)[k];
        const std::string at = "adjustments[" + std::to_string(k) + "]";
        if (!item.is_object())
            return tool_fail(at + " 必须是对象");

        int frame = 0;
        int dx = 0;
        int dy = 0;
        if (!json_util::get_int(item, "frame", frame))
            return tool_fail(at + ".frame 必须是整数");
        if (frame < 2 || frame > n)
        {
            return tool_fail(at + ".frame 必须在 2-" + std::to_string(n)
                             + " 之间(第 1 帧是基准帧,不可调整)");
        }
        if (!json_util::get_int(item, "dx", dx) || !json_util::get_int(item, "dy", dy))
            return tool_fail(at + " 的 dx / dy 必须是整数");

        const std::size_t idx = static_cast<std::size_t>(frame - 1);
        raw[idx].first += dx;
        raw[idx].second += dy;
    }

    int new_w = 0;
    int new_h = 0;
    std::vector<std::pair<int, int>> new_offsets;
    std::string err;
    if (!normalize_offsets(fs, raw, new_w, new_h, new_offsets, err))
        return tool_fail(err);

    auto upd = ctx.index->update_frame_set_offsets(id, new_w, new_h, new_offsets);
    if (!upd)
        return tool_fail(upd.err, upd.detail);

    std::string msg = "已调整帧集 " + id;
    if (new_w != fs.info.canvas_w || new_h != fs.info.canvas_h)
    {
        msg += "\n画布: " + std::to_string(fs.info.canvas_w) + "x"
               + std::to_string(fs.info.canvas_h) + " -> " + std::to_string(new_w) + "x"
               + std::to_string(new_h);
    }
    return tool_ok(std::move(msg));
}

ToolResult ImageTool::image_check_bounds(const std::string& argument, const ToolContext& ctx)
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

    const std::string advice = "该结果仅作参考,不一定准确.";
    std::vector<Rect> bounds;
    sprite::alpha_connected_bounds(img, bounds);
    if (bounds.empty())
        return tool_ok("包围盒数量: 0\n结论: 没有检测到不透明像素,无法对该图执行拆帧操作。"
                       + advice);

    const std::string count_line = "包围盒数量: " + std::to_string(bounds.size()) + "\n";
    if (bounds.size() > 100)
        return tool_ok(count_line + "结论: 包围盒过多,疑似粒子特效,无法对该图执行拆帧操作。"
                       + advice);

    long long sum_area = 0;
    int min_w = bounds[0].w;
    int min_h = bounds[0].h;
    int max_w = bounds[0].w;
    int max_h = bounds[0].h;
    for (const Rect& r : bounds)
    {
        sum_area += static_cast<long long>(r.w) * r.h;
        min_w = std::min(min_w, r.w);
        min_h = std::min(min_h, r.h);
        max_w = std::max(max_w, r.w);
        max_h = std::max(max_h, r.h);
    }

    const long long image_area =
        static_cast<long long>(img.width()) * static_cast<long long>(img.height());
    if (image_area > sum_area * 8)
        return tool_ok(count_line + "结论: 空白过多,疑似粒子特效,无法对该图执行拆帧操作。"
                       + advice);

    const long long max_area = static_cast<long long>(max_w) * max_h;
    const long long min_area = static_cast<long long>(min_w) * min_h;
    const bool has_tiny = max_area > min_area * 10;

    std::string msg = count_line;
    msg += "尺寸范围: " + std::to_string(min_w) + "x" + std::to_string(min_h) + " ~ "
           + std::to_string(max_w) + "x" + std::to_string(max_h) + "\n";
    if (has_tiny)
        msg += "结论: 需要视觉模型合并包围盒。";
    else
        msg += "结论: 包围盒正常,一般无需视觉模型合并。";
    return tool_ok(std::move(msg));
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

    if (!j.contains("use_vision") || !j["use_vision"].is_boolean())
        return tool_fail("缺少布尔参数 use_vision");
    const bool use_vision = j["use_vision"].get<bool>();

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
        [&ctx, &preview_path, &merge_note, use_vision](const Image& src, std::vector<Rect>& bounds)
    {
        if (!use_vision || static_cast<int>(bounds.size()) < 2)
            return;

        if (ctx.vision_client.config.model.empty())
        {
            merge_note = "未配置视觉模型,跳过包围盒合并";
            return;
        }

        Image full;
        if (!sprite::make_bounds_preview(src, bounds, full))
        {
            merge_note = "生成标注缩略图失败,跳过包围盒合并";
            return;
        }
        double scale_x = 1.0;
        double scale_y = 1.0;
        const Image preview = scale_preview(full, &scale_x, &scale_y);
        if (preview.empty() || !preview.save(preview_path))
        {
            merge_note = "生成标注缩略图失败,跳过包围盒合并";
            return;
        }

        // 图上的红框和文本里的编号靠位置对应。坐标先换算到缩略图,省得模型自己做除法
        std::string list;
        for (std::size_t i = 0; i < bounds.size(); ++i)
        {
            const Rect& r = bounds[i];
            list += std::to_string(i) + ": x=" + std::to_string(preview_coord(r.x, scale_x))
                    + " y=" + std::to_string(preview_coord(r.y, scale_y))
                    + " w=" + std::to_string(std::max(1, preview_coord(r.w, scale_x)))
                    + " h=" + std::to_string(std::max(1, preview_coord(r.h, scale_y))) + "\n";
        }

        const std::string requirement =
            "这张图是从一张精灵表里按像素连通区域自动分割的结果,红色矩形框标出了每一块。\n"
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

    int canvas_w = 0;
    int canvas_h = 0;
    for (const auto& f : frames)
    {
        canvas_w = std::max(canvas_w, f.width());
        canvas_h = std::max(canvas_h, f.height());
    }
    std::vector<std::pair<int, int>> offsets;
    offsets.reserve(frames.size());
    for (const auto& f : frames)
        offsets.emplace_back((canvas_w - f.width()) / 2, (canvas_h - f.height()) / 2);

    auto target = ctx.index->prepare_frame_set(id, n);
    if (!target)
        return tool_fail(target.err, target.detail);

    if (!ensure_parent(target.value.abs_paths.front(), e))
        return e;
    if (!clear_old_frames(target.value.abs_dir, e))
        return e;

    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        if (!commit(frames[i], target.value.abs_paths[i], e))
            return e;
    }

    auto set_id = ctx.index->register_frame_set(id, n, canvas_w, canvas_h, rows, cols, offsets);
    if (!set_id)
        return tool_fail(set_id.err, set_id.detail);

    std::string msg =
        "已拆出 " + std::to_string(n) + " 帧, 源图: " + id + " (" + size_of(img) + ")";
    msg += "\n帧集索引: " + set_id.value;
    msg += "\n画布: " + std::to_string(canvas_w) + "x" + std::to_string(canvas_h) + ", 网格: "
           + std::to_string(rows) + " 行 x " + std::to_string(cols) + " 列, 初始偏移: 居中";
    if (!merge_note.empty())
        msg += "\n" + merge_note;
    return tool_ok(msg);
}
