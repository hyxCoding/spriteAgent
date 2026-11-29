#include "tools/shell_tool.hpp"

#include <algorithm>
#include <json.hpp>
#include <utility>

#include "common/json_util.hpp"
#include "tools/tool_context.hpp"

using json = nlohmann::json;

namespace
{

constexpr int kDefaultTimeoutMs = 30000;
constexpr int kMinTimeoutMs = 1000;
constexpr int kMaxTimeoutMs = 600000;

// 把执行结果拼成模型能读的文本。
// 被拒和超时算失败;非零退出码不算 —— 那是有信息量的正常结果,由模型判断要不要重试
ToolResult format_result(const CmdResult& r, int timeout_ms)
{
    if (r.denied)
    {
        return tool_fail(r.out);
    }

    std::string text;
    if (r.timed_out)
    {
        text += "命令在 " + std::to_string(timeout_ms) + " ms 内未结束,已终止整个进程树\n";
    }
    text += r.out.empty() ? std::string("(无输出)") : r.out;
    text += "\n[退出码] " + std::to_string(r.exit_code);

    if (r.timed_out)
    {
        return tool_fail(std::move(text));
    }
    return tool_ok(std::move(text));
}

}  // namespace

ShellTool::ShellTool(ProcessRunner& runner, ShellPolicy policy)
    : m_runner(runner), m_policy(std::move(policy))
{
}

ToolResult ShellTool::execute(const std::string& argument, ToolContext& ctx) const
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法的 JSON 对象");

    std::string cmd;
    if (!json_util::get_str(j, "cmd", cmd))
        return tool_fail("缺少字符串参数 cmd");
    if (cmd.empty())
        return tool_fail("cmd 为空");

    int timeout_ms = kDefaultTimeoutMs;
    if (!json_util::get_int_opt(j, "timeout_ms", timeout_ms))
        return tool_fail("timeout_ms 必须是整数");
    timeout_ms = std::clamp(timeout_ms, kMinTimeoutMs, kMaxTimeoutMs);

    // 1) 策略:denied 只可能来自这里
    CmdResult result;
    const ShellVerdict verdict = m_policy.check(cmd);
    if (verdict == ShellVerdict::Allow)
    {
        // 2) 执行
        result = m_runner.run(cmd, timeout_ms);
    }

    else if (verdict == ShellVerdict::Ask)
    {
        // 没装回调就是拒绝 —— 宁可少执行,不可默认放行
        if (ctx.shell_ask && ctx.shell_ask(cmd))
        {
            result = m_runner.run(cmd, timeout_ms);
        }
        else
        {
            result.denied = true;
            result.out = "命令被用户拒绝,未执行:" + cmd;
        }
    }

    else
    {
        result.denied = true;
        result.out = "命令被安全策略拒绝,未执行:" + cmd;
    }

    // 3) 结果回填成文本 + 退出码
    return format_result(result, timeout_ms);
}
