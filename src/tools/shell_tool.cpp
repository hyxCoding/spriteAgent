#include "tools/shell_tool.hpp"

#include <algorithm>
#include <json.hpp>
#include <utility>

using json = nlohmann::json;

namespace
{

constexpr int kDefaultTimeoutMs = 30000;
constexpr int kMinTimeoutMs = 1000;
constexpr int kMaxTimeoutMs = 600000;

// 把执行结果拼成模型能读的文本
std::string format_result(const CmdResult& r, int timeout_ms)
{
    if (r.denied)
    {
        return "错误:" + r.out;
    }

    std::string text;
    if (r.timed_out)
    {
        text += "错误:命令在 " + std::to_string(timeout_ms) + " ms 内未结束,已终止整个进程树\n";
    }
    text += r.out.empty() ? std::string("(无输出)") : r.out;
    text += "\n[退出码] " + std::to_string(r.exit_code);
    return text;
}

}  // namespace

ShellTool::ShellTool(ProcessRunner& runner, ShellPolicy policy)
    : m_runner(runner), m_policy(std::move(policy))
{
}

std::string ShellTool::execute(const std::string& argument) const
{
    auto j = json::parse(argument, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        return "错误:参数不是合法的 JSON 对象";
    }
    if (!j.contains("cmd") || !j["cmd"].is_string())
    {
        return "错误:缺少字符串参数 cmd";
    }

    const std::string cmd = j["cmd"].get<std::string>();
    if (cmd.empty())
    {
        return "错误:cmd 为空";
    }

    int timeout_ms = kDefaultTimeoutMs;
    if (j.contains("timeout_ms") && !j["timeout_ms"].is_null())
    {
        if (!j["timeout_ms"].is_number_integer())
        {
            return "错误:timeout_ms 必须是整数";
        }
        timeout_ms = std::clamp(j["timeout_ms"].get<int>(), kMinTimeoutMs, kMaxTimeoutMs);
    }

    // 1) 策略:denied 只可能来自这里
    CmdResult result;
    const ShellVerdict verdict = m_policy.check(cmd);
    if (verdict == ShellVerdict::Allow)
    {
        // 2) 执行
        result = m_runner.run(cmd, timeout_ms);
    }
    else
    {
        result.denied = true;
        result.out = (verdict == ShellVerdict::Deny)
                         ? "命令被安全策略拒绝,未执行:" + cmd
                         : "命令需要用户确认,当前未接入交互确认,已拒绝:" + cmd;
    }

    // 3) 结果回填成文本 + 退出码
    return format_result(result, timeout_ms);
}
