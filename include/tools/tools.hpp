#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "common/tool_spec.hpp"
#include "tools/tool_def.hpp"
#include "tools/tool_result.hpp"

struct ToolContext;

using ToolInfos = std::vector<ToolSpec>;

// 一次 run 用的工具表:只负责存和查,不知道工具从哪来。
// 内置的由 ToolRegistry 给,MCP 的由 McpRegistry 给,拼装是 Agent 的事。
// 表里存 shared_ptr<const ToolEntry> —— 工具定义是不可变模板,多实例共享同一份。
class Tools
{
   public:
    Tools() = default;
    Tools(const Tools&) = delete;
    Tools& operator=(const Tools&) = delete;

    // 允许移动:Agent 里是值成员,需要能整体换一份新表
    Tools(Tools&&) = default;
    Tools& operator=(Tools&&) = default;
    ~Tools() = default;

    // 按 entry->name 入表。重名不覆盖,先注册的那份留着,后面那条只出声
    void add(std::shared_ptr<const ToolEntry> entry);

    void clear();

    bool contains(const std::string& name) const;

    // 查表执行。入口统一检查取消 / 超时,命中就直接返回。
    // 失败时 detail 不带 "错误:" 前缀,由 Agent 统一加
    ToolResult
    execute(const std::string& name, const std::string& argument, ToolContext& ctx) const;

    // 当前表的一份快照。返回值而不是引用:表随时可能被 MCP 刷新换掉
    ToolInfos get_tools() const;

   private:
    std::map<std::string, std::shared_ptr<const ToolEntry>> m_tools;
};
