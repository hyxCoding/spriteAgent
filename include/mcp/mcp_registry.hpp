#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/result.hpp"
#include "mcp/mcp_types.hpp"
#include "tools/tool_def.hpp"

namespace mcp
{

class McpClient;

// 全局 MCP 仓库。连接是进程级的,Agent 每轮从里面取当前快照。
// 和 Tools 不同:Tools 是"每个 Agent 一张表",这里管进程内唯一的连接池。
//
// 只有两个真相:Entry::tools 是"加载了什么",cfg.enabled 是"放不放行"。
// tool_entries() 是纯函数,现拼现给,没有聚合缓存也没有脏标记。
class McpRegistry
{
   public:
    struct Info
    {
        std::string name;
        bool enabled = false;
        ConnState state = ConnState::Idle;
        std::size_t tools = 0;
        std::string error;
    };

    static McpRegistry& instance();

    McpRegistry(const McpRegistry&) = delete;
    McpRegistry& operator=(const McpRegistry&) = delete;

    ~McpRegistry();

    // 只建 Entry,不连网
    void set_servers(std::vector<ServerConfig> servers);

    // 新增/修改都会立刻 reload 那一个;新加的默认停用,修改沿用原开关
    bool add_server(ServerConfig server);
    bool remove_server(const std::string& name);
    bool update_server(const std::string& name, ServerConfig server);

    // 只改开关,不碰连接也不碰 tools 缓存
    bool enable(const std::string& name);
    bool disable(const std::string& name);

    // 没加载过才拉,加载过直接返回 true
    bool load(const std::string& name);

    // 强制重拉。无视 enabled —— 停用的也要先缓存好。
    // 失败返回 false,原因见 list() 的 error
    bool reload(const std::string& name);

    // 当前可用工具,现拼。停用的、没加载成功的、连接挂了的都不进来
    std::vector<std::shared_ptr<const ToolEntry>> tool_entries() const;

    // 给 /mcp 列表用:名字、开关、连接状态、工具数、错误,一次取齐
    std::vector<Info> list() const;

   private:
    McpRegistry() = default;

    struct Entry
    {
        ServerConfig cfg;
        std::unique_ptr<McpClient> client;

        // nullopt = 还没加载成功;空 vector = 加载过,但这个 server 没工具
        std::optional<std::vector<ToolDef>> tools;
        std::string last_error;
    };

    // 建 Entry。接 stdio 时在这里按 cfg.kind 分派
    static Entry make_entry(ServerConfig cfg);

    // enable/disable 共用
    bool set_enabled(const std::string& name, bool on);

    // detail 不带"错误:"前缀,由 Agent 统一加
    Result<std::string>
    call(const std::string& server, const std::string& tool, const std::string& args);

    Entry* find_server(const std::string& name);
    const Entry* find_server(const std::string& name) const;

    std::vector<Entry> m_servers;
};

}  // namespace mcp
