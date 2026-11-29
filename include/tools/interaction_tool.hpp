#pragma once

#include <string>

#include "tools/tool_result.hpp"

struct ToolContext;

// 交互工具:把"问用户"和"给用户看阶段总结"做成工具。
// 这里只管参数和结果,终端 IO 由 ToolContext 里的回调提供
class InteractionTool
{
   public:
    // {"question":"...","options":["a","b"],"multiple":false} -> 用户的回答
    static ToolResult ask_user(const std::string& argument, ToolContext& ctx);

    // {"body":"..."} -> 让上层显示一块阶段总结
    static ToolResult report_summary(const std::string& argument, ToolContext& ctx);
};
