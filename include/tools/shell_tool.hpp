#pragma once

#include <string>

#include "tools/process_runner.hpp"
#include "tools/shell_policy.hpp"
#include "tools/tool_result.hpp"

// 组合层:先问策略,再交给 ProcessRunner 执行,最后把结果拼成给模型看的文本
class ShellTool
{
   public:
    // runner 由外部注入并长期持有(并发计数要跨调用);policy 按值拷一份
    ShellTool(ProcessRunner& runner, ShellPolicy policy);

    // {"cmd":"命令行","timeout_ms":30000} -> 合并输出 + 退出码;
    // 被拒 / 超时返回失败的 Result
    ToolResult execute(const std::string& argument) const;

   private:
    ProcessRunner& m_runner;
    ShellPolicy m_policy;
};
