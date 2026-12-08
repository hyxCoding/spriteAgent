#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "tools/tool_def.hpp"

// 内置工具的注册表:定义 + 开关。
// 只管内置工具,MCP 那批归 McpRegistry,两边在 Agent::refresh_tools 里汇合。
//
// 开关放这里而不是 Tools 里:Tools 每个 Agent 一份,而且每轮 clear 重建,
// 状态会丢。这里是进程级的,所有实例共用同一套开关。
class ToolRegistry
{
   public:
    static ToolRegistry& instance();

    ToolRegistry(const ToolRegistry&) = delete;
    ToolRegistry& operator=(const ToolRegistry&) = delete;

    // 当前启用的内置工具。现拼,不缓存 —— 只有十几个,不值得维护失效逻辑
    std::vector<std::shared_ptr<const ToolEntry>> available() const;

    // 关掉只是不再出现在 available() 里,定义还在,enable 就能回来
    bool enable(const std::string& name);
    bool disable(const std::string& name);

    struct Info
    {
        std::string name;
        bool enabled = true;
    };

    // 全部内置工具及开关状态,给 /tools 用
    std::vector<Info> list() const;

   private:
    ToolRegistry();

    std::vector<std::shared_ptr<const ToolEntry>> m_entries;
    std::set<std::string> m_disabled;
};
