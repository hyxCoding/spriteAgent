#pragma once

#include <memory>
#include <string>
#include <vector>

#include "adapter/types.hpp"
#include "mcp/mcp_types.hpp"
#include "mcp/transport.hpp"

// 一个 MCP server 的会话。负责 id 分配、initialize 握手、tools/list 分页、
// tools/call 的结果归一化。传输怎么实现它完全不关心
namespace mcp
{

class McpClient
{
   public:
    McpClient(ServerConfig cfg, std::unique_ptr<ITransport> transport);
    ~McpClient();

    McpClient(const McpClient&) = delete;
    McpClient& operator=(const McpClient&) = delete;

    // initialize + notifications/initialized。成功才进 Ready,失败进 Failed 并记原因
    bool connect();

    // 拿全量工具列表(内部处理 nextCursor 分页)。失败时 out 保持空
    bool list_tools(std::vector<ToolDef>& out);

    // 调用。args_json 是模型给的 arguments 原文,必须是 JSON 对象
    adapter::Result<std::string> call_tool(const std::string& name, const std::string& args_json);

    // 断开并回到 Idle,下次 connect 重新握手。/mcp enable 用它做重连
    void reset();

    ConnState state() const
    {
        return m_state;
    }

    const std::string& last_error() const
    {
        return m_last_error;
    }

    const ServerConfig& config() const
    {
        return m_cfg;
    }

   private:
    adapter::Result<nlohmann::json>
    rpc(const std::string& method, const nlohmann::json& params, int timeout_ms);

    void fail(const std::string& why);

    ServerConfig m_cfg;
    std::unique_ptr<ITransport> m_transport;
    ConnState m_state = ConnState::Idle;
    std::string m_last_error;
    int m_next_id = 1;
};

}  // namespace mcp
