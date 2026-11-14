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
    Result<nlohmann::json> request(const nlohmann::json& msg, int timeout_ms) override;
    bool notify(const nlohmann::json& msg, std::string& err) override;
    void close() override;
    bool alive() const override;

   private:
    Result<nlohmann::json> post(const nlohmann::json& msg, int timeout_ms, bool expect_reply);

    ServerConfig m_cfg;
    std::string m_session_id;
    bool m_closed = false;
};

}  // namespace mcp
