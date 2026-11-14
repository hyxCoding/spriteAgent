#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "common/result.hpp"
#include "common/tool_spec.hpp"
#include "mcp/mcp_client.hpp"
#include "mcp/mcp_types.hpp"
#include "tools/tool_def.hpp"

// 全局 MCP 仓库。agent 不持有它 —— 子代理是 run_subagent 里现场造出来的,
// 传引用不现实,所以用单例。它和 Tools 不一样:Tools 是"每个 Agent 一张表",
// 这里管的是进程内唯一的连接池,属于共享资源
//
// 唯一要记住的约定:snapshot() / tool_entries() 是**唯一可能阻塞的读操作**,
// 只在有 server 变脏(enable/disable/reload/首次)时才会连网。调用方应该
// 在建工具表时调一次,不要在工具循环里反复调
namespace mcp
{

class McpRegistry
{
   public:
    static McpRegistry& instance();

    McpRegistry(const McpRegistry&) = delete;
    McpRegistry& operator=(const McpRegistry&) = delete;

    // 读 mcp.json。文件不存在当"没有配 MCP",返回 true;内容坏了才返回 false
    bool load(const std::string& path);

    // 重读上次 load 的文件,全量重建
    bool reload();

    bool enable(const std::string& name);
    bool disable(const std::string& name);

    // 当前所有 MCP 工具。revision 没变时直接返回缓存
    const std::vector<ToolSpec>& snapshot();

    // 当前所有 MCP 工具的定义,可直接加进任意 Tools 实例。
    // revision 没变时返回同一份缓存,所以各 Agent 共享同一批 ToolEntry,
    // 不会每轮对话都新建一批
    //
    // 每个 entry 的执行体只捕获注册名,调用时走 call() —— server 停用或
    // reload 之后,注册名在索引里查不到,自然返回失败。不捕获 client 指针,
    // 是因为那些 client 归本类所有,可能被 close_all 销毁
    const std::vector<std::shared_ptr<const ToolEntry>>& tool_entries();

    // 工具集的版本号。变了就说明该重建 Tools 表
    std::uint64_t revision() const
    {
        return m_revision;
    }

    // 按注册名调用。未命中 / server 不可用都返回失败的 Result,
    // detail 不带 "错误:" 前缀 —— 那个前缀由 Agent 写回上下文时统一加
    Result<std::string> call(const std::string& registered, const std::string& args);

    std::vector<std::string> names() const;
    ConnState state(const std::string& name) const;
    std::string last_error(const std::string& name) const;
    std::size_t tool_count(const std::string& name) const;

    const std::string& load_error() const
    {
        return m_load_error;
    }

    const std::vector<std::string>& warnings() const
    {
        return m_warnings;
    }

   private:
    McpRegistry() = default;

    // 注册名 -> 该用哪个 server 的哪个原名去调
    struct Target
    {
        std::size_t server = 0;
        std::string tool;
    };

    struct Entry
    {
        ServerConfig cfg;
        std::unique_ptr<McpClient> client;
        std::vector<ToolDef> tools;
        std::string last_error;
    };

    void close_all();
    // revision 变了才重建两批缓存,两个缓存共用同一个版本号
    void ensure_built();
    void rebuild_snapshot();
    void rebuild_entries();

    Entry* find_server(const std::string& name);
    const Entry* find_server(const std::string& name) const;

    std::string m_path;
    std::vector<Entry> m_servers;
    std::vector<ToolSpec> m_snapshot;
    std::vector<std::shared_ptr<const ToolEntry>> m_entries;
    std::map<std::string, Target> m_index;
    std::string m_load_error;
    std::vector<std::string> m_warnings;

    // 快照版本。所有会改变工具集的写操作都 ++m_revision,
    // ensure_built() 发现和 m_built_revision 不相等才重建
    std::uint64_t m_revision = 1;
    std::uint64_t m_built_revision = 0;
};

}  // namespace mcp
