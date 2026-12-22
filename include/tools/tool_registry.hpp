#pragma once

#include <memory>
#include <vector>

#include "tools/tool_def.hpp"

// 内置工具的注册表:只提供内置工具定义。
// 只管内置工具,MCP 那批归 McpRegistry,两边在 Agent::refresh_tools 里汇合。
class ToolRegistry
{
   public:
    static ToolRegistry& instance();

    ToolRegistry(const ToolRegistry&) = delete;
    ToolRegistry& operator=(const ToolRegistry&) = delete;

    // 全部内置工具
    std::vector<std::shared_ptr<const ToolEntry>> available() const;

   private:
    ToolRegistry();

    std::vector<std::shared_ptr<const ToolEntry>> m_entries;
};
