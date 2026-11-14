#pragma once

#include <json.hpp>
#include <string>

#include "mcp/mcp_types.hpp"
#include "mcp/transport.hpp"

// Streamable HTTP(2025-03-26):一个端点,POST JSON-RPC,响应可能是
// application/json 也可能是 text/event-stream。
// 旧的 GET /sse 那套没做 —— 它要一条常驻长连接,和现在"攒完整 body 才返回"的
// http 层不兼容,而且已经被规范废弃
namespace mcp
{

class HttpTransport : public ITransport
{
   public:
    explicit HttpTransport(ServerConfig cfg);

    bool start(std::string& err) override;
    adapter::Result<nlohmann::json> request(const nlohmann::json& msg, int timeout_ms) override;
    bool notify(const nlohmann::json& msg, std::string& err) override;
    void close() override;
    bool alive() const override;

    // 服务端在 initialize 的响应头里下发的会话 id,之后每个请求都要回带。
    // 供上层判断要不要重建会话
    const std::string& session_id() const
    {
        return m_session_id;
    }

   private:
    adapter::Result<nlohmann::json>
    post(const nlohmann::json& msg, int timeout_ms, bool expect_reply);

    ServerConfig m_cfg;
    std::string m_session_id;
    bool m_closed = false;
};

}  // namespace mcp
