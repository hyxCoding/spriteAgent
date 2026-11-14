#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "adapter/types.hpp"  // ToolInfos 就是适配层的中性工具声明 ToolSpec 的数组
#include "tools/tool_context.hpp"
#include "tools/tool_def.hpp"
#include "tools/tool_result.hpp"

using ToolInfos = std::vector<adapter::ToolSpec>;

// 一个 Agent 手里的工具表。
//
// 它不是单例:每个 Agent 自己持有一份,内容可以不同(主代理多一个 spawn_subagent,
// 子代理没有),MCP 工具刷新时各实例各自重建,互相不影响。
//
// 表里存的是 shared_ptr<const ToolEntry> —— 工具定义本身是不可变模板,
// 多个实例共享同一份。MCP 那批工具每次刷新都会产出新的一批,旧的仍被
// 尚未重建的实例持有,shared_ptr 负责让它们活到最后一个使用者放手。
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

    // 按 entry->name 入表。重名不覆盖 —— 先注册的那份留着,后面那条只出声。
    // 覆盖会让"谁最后注册谁生效"变成隐式规则,排查时只能读完全部注册代码
    void add(std::shared_ptr<const ToolEntry> entry);

    void clear();

    bool contains(const std::string& name) const;

    // 查表执行。入口统一检查取消 / 超时,命中就直接返回,不进工具实现。
    // 失败时 detail 不带 "错误:" 前缀,由调用方(Agent)统一加
    ToolResult
    execute(const std::string& name, const std::string& argument, ToolContext& ctx) const;

    // 生成给适配层的声明列表。返回值而不是引用:它是当前表的一份快照,
    // 表本身随时可能被 MCP 刷新换掉
    ToolInfos get_tools() const;

   private:
    std::map<std::string, std::shared_ptr<const ToolEntry>> m_tools;
};

// 全部内置工具的模板。第一次调用时构造,之后一直返回同一份 —— 所有 Tools
// 实例共享这十几个 shared_ptr,不复制任何 std::function。
//
// 这里不含 spawn_subagent:它要跑一个 Agent,只有 Agent 自己知道怎么跑,
// 所以由 Agent 构造时单独注册(见 Agent::make_spawn_entry)
const std::vector<std::shared_ptr<const ToolEntry>>& builtin_templates();
