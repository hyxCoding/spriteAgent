#include "tools/interaction_tool.hpp"

#include <json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "common/json_util.hpp"
#include "tools/tool_context.hpp"

using json = nlohmann::json;

namespace
{

// 选项上限。schema 里的 maxItems 只是给模型看的建议,这里再兜一次
constexpr std::size_t kMaxOptions = 4;

// 总结正文上限(字节)。模型偶尔会把整段过程复述一遍,那不是总结
constexpr std::size_t kMaxSummaryBytes = 150;

// 取 options。缺字段 / null 都算"没给",由调用方决定是自由回答
bool get_options(const json& j, std::vector<std::string>& out, std::string& err)
{
    const auto it = j.find("options");
    if (it == j.end() || it->is_null())
        return true;

    if (!it->is_array())
    {
        err = "options 必须是字符串数组";
        return false;
    }

    for (const auto& v : *it)
    {
        if (out.size() >= kMaxOptions)
        {
            break;
        }

        if (!v.is_string())
        {
            err = "options 里必须全是字符串";
            return false;
        }

        std::string s = v.get<std::string>();
        if (s.empty())
        {
            err = "options 里有空字符串";
            return false;
        }
        out.push_back(std::move(s));
    }
    return true;
}

}  // namespace

ToolResult InteractionTool::ask_user(const std::string& argument, ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    AskRequest req;
    if (!json_util::get_str(j, "question", req.question))
        return tool_fail("缺少字符串参数 question");
    if (req.question.empty())
        return tool_fail("question 为空");

    std::string err;
    if (!get_options(j, req.options, err))
        return tool_fail(err);

    if (!json_util::get_bool_opt(j, "multiple", false, req.multiple))
        return tool_fail("multiple 必须是布尔值");

    // 没装回调就是没法交互
    if (!ctx.ask)
        return tool_fail("当前环境不支持向用户提问。");

    const std::string answer = ctx.ask(req);
    if (answer.empty())
        return tool_fail("用户没有回答");

    return tool_ok("用户回答: " + answer);
}

ToolResult InteractionTool::report_summary(const std::string& argument, ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    std::string body;
    if (!json_util::get_str(j, "body", body))
        return tool_fail("缺少字符串参数 body");
    if (body.empty())
        return tool_fail("body 为空");
    if (body.size() > kMaxSummaryBytes)
        return tool_fail("body 超过 " + std::to_string(kMaxSummaryBytes) + " 字节,压短再报");

    if (!ctx.summary)
        return tool_fail("当前环境不支持阶段总结。");

    ctx.summary(body);
    return tool_ok("已向用户汇报阶段总结");
}
