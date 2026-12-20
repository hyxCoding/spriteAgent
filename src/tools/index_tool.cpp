#include "tools/index_tool.hpp"

#include <json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "common/encoding.hpp"
#include "common/json_util.hpp"
#include "index/file_index.hpp"
#include "tools/tool_context.hpp"

using json = nlohmann::json;

namespace
{

// 单次返回 / 查询上限,防模型一口气要全部
constexpr int kMaxList = 500;
constexpr std::size_t kMaxIds = 50;

file_index::FileIndex* get_index(const ToolContext& ctx, ToolResult& e)
{
    if (ctx.index == nullptr || !ctx.index->is_open())
    {
        e = tool_fail("工作目录索引未启用");
        return nullptr;
    }
    return ctx.index;
}

// 列表里的一行: id | 相对路径 | 64x64 | 描述
// 帧集: id | [帧集] 相对目录/ | 8 帧 画布 64x64 | 描述
std::string row_of(const file_index::Entry& en)
{
    std::string out = en.id;
    out += " | ";
    if (en.is_frame_set)
    {
        out += "[帧集] ";
        out += en.rel_path;
        out += " | ";
        out += std::to_string(en.frame_count) + " 帧 画布 " + std::to_string(en.width) + "x"
               + std::to_string(en.height);
    }
    else
    {
        out += en.rel_path;
        out += " | ";
        out += std::to_string(en.width) + "x" + std::to_string(en.height);
    }
    out += " | ";
    out +=
        en.description.empty() ? std::string("(无描述)") : encoding::clip_utf8(en.description, 30);
    return out;
}

// ids 数组:每项非空字符串
bool parse_ids(const json& j, std::vector<std::string>& out, ToolResult& e)
{
    const auto it = j.find("ids");
    if (it == j.end() || !it->is_array() || it->empty())
    {
        e = tool_fail("缺少非空数组参数 ids");
        return false;
    }
    if (it->size() > kMaxIds)
    {
        e = tool_fail("ids 最多 " + std::to_string(kMaxIds) + " 个");
        return false;
    }

    for (const auto& item : *it)
    {
        if (!item.is_string() || item.get_ref<const std::string&>().empty())
        {
            e = tool_fail("ids 里必须全是非空字符串");
            return false;
        }
        out.push_back(item.get<std::string>());
    }
    return true;
}

}  // namespace

ToolResult IndexTool::list(const std::string& argument, const ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    ToolResult e;
    file_index::FileIndex* idx = get_index(ctx, e);
    if (idx == nullptr)
        return e;

    bool missing_only = false;
    if (!json_util::get_bool_opt(j, "missing_only", false, missing_only))
        return tool_fail("参数 missing_only 必须是 true 或 false");

    int limit = 200;
    if (!json_util::get_int_opt(j, "limit", limit))
        return tool_fail("参数 limit 必须是整数");
    if (limit <= 0 || limit > kMaxList)
        return tool_fail("参数 limit 必须在 1-" + std::to_string(kMaxList) + " 之间");

    auto page = idx->list(missing_only, limit);
    if (!page)
        return tool_fail(page.detail);

    if (page.value.total == 0)
        return tool_ok("工作目录里还没有图片或帧集");

    std::string out = "共 " + std::to_string(page.value.total) + " 个索引,其中 "
                      + std::to_string(page.value.missing) + " 个没有描述";
    if (missing_only)
        out += "(只列没有描述的)";
    out += "\n";

    for (const auto& en : page.value.items)
        out += row_of(en) + "\n";

    const int shown = static_cast<int>(page.value.items.size());
    const int match = missing_only ? page.value.missing : page.value.total;
    if (shown < match)
    {
        out += "只列了前 " + std::to_string(shown) + " 条,还有 " + std::to_string(match - shown)
               + " 条;调大 limit 或加 missing_only 缩小范围\n";
    }

    out.pop_back();  // 去掉最后一个换行
    return tool_ok(std::move(out));
}

ToolResult IndexTool::get(const std::string& argument, const ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    ToolResult e;
    file_index::FileIndex* idx = get_index(ctx, e);
    if (idx == nullptr)
        return e;

    std::vector<std::string> ids;
    if (!parse_ids(j, ids, e))
        return e;

    auto found = idx->find_many(ids);
    if (!found)
        return tool_fail(found.detail);

    if (found.value.empty())
        return tool_fail("没有任何一条查到");

    std::string out;
    for (const file_index::Entry& en : found.value)
    {
        out += en.id + "\n";
        if (en.is_frame_set)
        {
            out += "  帧集: " + en.rel_path + "\n";
            out += "  画布: " + std::to_string(en.width) + "x" + std::to_string(en.height) + "\n";
            out += "  帧数: " + std::to_string(en.frame_count) + "\n";
            out +=
                "  网格: " + std::to_string(en.rows) + " 行 x " + std::to_string(en.cols) + " 列\n";
            out += "  偏移:\n";
            for (std::size_t i = 0; i < en.offsets.size(); ++i)
            {
                out += "    " + std::to_string(i + 1) + ": (" + std::to_string(en.offsets[i].first)
                       + ", " + std::to_string(en.offsets[i].second) + ")\n";
            }
        }
        else
        {
            out += "  文件: " + en.rel_path + "\n";
            out += "  尺寸: " + std::to_string(en.width) + "x" + std::to_string(en.height) + "\n";
        }
        out += "  描述: "
               + (en.description.empty() ? std::string("(空,需要问用户)") : en.description) + "\n";
    }

    if (found.value.size() < ids.size())
        out += "另外 " + std::to_string(ids.size() - found.value.size()) + " 个 id 查不到\n";

    out.pop_back();
    return tool_ok(std::move(out));
}

ToolResult IndexTool::set_description(const std::string& argument, const ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    ToolResult e;
    file_index::FileIndex* idx = get_index(ctx, e);
    if (idx == nullptr)
        return e;

    const auto it = j.find("items");
    if (it == j.end() || !it->is_array() || it->empty())
        return tool_fail("缺少非空数组参数 items");
    if (it->size() > kMaxIds)
        return tool_fail("items 最多 " + std::to_string(kMaxIds) + " 条");

    std::vector<std::pair<std::string, std::string>> items;
    for (const auto& item : *it)
    {
        if (!item.is_object())
            return tool_fail("items 里必须全是对象");

        std::string id;
        std::string desc;
        if (!json_util::get_str(item, "id", id) || id.empty())
            return tool_fail("items 里每一项都要有非空的 id");
        if (!json_util::get_str(item, "description", desc))
            return tool_fail("items 里每一项都要有 description(可以是空串)");

        items.emplace_back(std::move(id), std::move(desc));
    }

    auto n = idx->set_descriptions(items);
    if (!n)
        return tool_fail(n.detail);

    const int total = static_cast<int>(items.size());
    std::string out = "已更新 " + std::to_string(n.value) + " 条描述";
    if (n.value < total)
        out += ",另外 " + std::to_string(total - n.value) + " 个 id 不存在";
    return tool_ok(std::move(out));
}
