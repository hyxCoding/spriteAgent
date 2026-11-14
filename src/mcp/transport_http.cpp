#include "mcp/transport_http.hpp"

#include <cstddef>
#include <utility>
#include <vector>

#include "http_client.hpp"
#include "mcp/jsonrpc.hpp"

namespace mcp
{

using adapter::Err;
using adapter::make_error;
using nlohmann::json;

namespace
{

// 单个响应体上限。MCP 的 tools/list 在工具特别多的 server 上能到几 MB
constexpr std::size_t kMaxResponseBytes = 16 * 1024 * 1024;

adapter::Result<json> ok_json(json value)
{
    adapter::Result<json> r;
    r.value = std::move(value);
    return r;
}

std::string header_of(const std::vector<std::pair<std::string, std::string>>& headers,
                      const std::string& name)
{
    for (const auto& [key, value] : headers)
    {
        if (key == name)
            return value;
    }
    return std::string();
}

bool looks_like_sse(const std::string& content_type, const std::string& body)
{
    if (content_type.find("text/event-stream") != std::string::npos)
        return true;
    // 有些网关不带 Content-Type,只能看开头几个字节
    return body.rfind("event:", 0) == 0 || body.rfind("data:", 0) == 0;
}

// 从一整段 SSE 文本里挑出 id 匹配的那条响应。
// 服务端可能先推一条 notifications/message 再推响应,所以必须逐块筛,不能直接
// 拿第一个 data 去 parse
bool pick_sse_response(const std::string& body, int want_id, json& out)
{
    std::size_t pos = 0;
    while (pos < body.size())
    {
        std::size_t end = body.find("\n\n", pos);
        if (end == std::string::npos)
            end = body.size();

        const std::string block = body.substr(pos, end - pos);
        pos = (end == body.size()) ? body.size() : end + 2;

        std::string data;
        std::size_t line = 0;
        while (line < block.size())
        {
            std::size_t nl = block.find('\n', line);
            if (nl == std::string::npos)
                nl = block.size();

            std::string one = block.substr(line, nl - line);
            line = (nl == block.size()) ? block.size() : nl + 1;
            if (!one.empty() && one.back() == '\r')
                one.pop_back();

            // event: / id: / retry: 都不要,只取 data:
            if (one.rfind("data:", 0) != 0)
                continue;

            std::string chunk = one.substr(5);
            if (!chunk.empty() && chunk.front() == ' ')
                chunk.erase(0, 1);
            if (!data.empty())
                data.push_back('\n');
            data += chunk;
        }

        if (data.empty())
            continue;

        json j = json::parse(data, nullptr, false);
        if (j.is_discarded() || !is_response(j))
            continue;
        if (response_id(j) != want_id)
            continue;

        out = std::move(j);
        return true;
    }
    return false;
}

}  // namespace

HttpTransport::HttpTransport(ServerConfig cfg) : m_cfg(std::move(cfg))
{
}

bool HttpTransport::start(std::string& err)
{
    if (m_cfg.url.empty())
    {
        err = "MCP server " + m_cfg.name + " 没有配置 url";
        return false;
    }
    if (m_cfg.url.rfind("http://", 0) != 0 && m_cfg.url.rfind("https://", 0) != 0)
    {
        err = "MCP server " + m_cfg.name + " 的 url 必须以 http:// 或 https:// 开头: " + m_cfg.url;
        return false;
    }

    m_closed = false;
    return true;
}

adapter::Result<json> HttpTransport::request(const json& msg, int timeout_ms)
{
    return post(msg, timeout_ms, /*expect_reply=*/true);
}

bool HttpTransport::notify(const json& msg, std::string& err)
{
    auto res = post(msg, m_cfg.timeout_ms, /*expect_reply=*/false);
    if (!res)
    {
        err = res.detail;
        return false;
    }
    return true;
}

void HttpTransport::close()
{
    // 规范里有个可选的 DELETE 用来主动结束会话,但不是所有实现都认,
    // 而且进程退出时连接本来就会断。这里只标状态,不发请求
    m_closed = true;
    m_session_id.clear();
}

bool HttpTransport::alive() const
{
    return !m_closed;
}

adapter::Result<json> HttpTransport::post(const json& msg, int timeout_ms, bool expect_reply)
{
    if (m_closed)
        return make_error<json>(Err::Transport, "MCP 连接已关闭");

    http::Request req;
    req.url = m_cfg.url;
    req.headers = m_cfg.headers;
    req.headers.emplace_back("Content-Type", "application/json");
    req.headers.emplace_back("Accept", "application/json, text/event-stream");
    if (!m_session_id.empty())
        req.headers.emplace_back("Mcp-Session-Id", m_session_id);

    req.body = msg.dump(-1, ' ', false, json::error_handler_t::replace);
    req.read_timeout_sec = (timeout_ms <= 0) ? 60 : (timeout_ms + 999) / 1000;
    req.max_bytes = kMaxResponseBytes;

    const http::Response res = http::post(req);

    // 会话 id 只在 initialize 时下发,后面保持原值
    const std::string sid = header_of(res.headers, "mcp-session-id");
    if (!sid.empty())
        m_session_id = sid;

    if (res.ok)
    {
        if (res.status == 401 || res.status == 403)
        {
            return make_error<json>(Err::Auth,
                                    "MCP 认证失败(HTTP " + std::to_string(res.status) + ")");
        }
        if (res.status == 429)
            return make_error<json>(Err::RateLimit, "MCP 被限流(HTTP 429)");
        if (res.status >= 500)
        {
            return make_error<json>(Err::Server,
                                    "MCP 服务端错误(HTTP " + std::to_string(res.status) + ")");
        }
        if (res.status >= 400)
        {
            return make_error<json>(Err::BadResponse,
                                    "MCP 请求被拒绝(HTTP " + std::to_string(res.status)
                                        + "): " + res.body.substr(0, 200));
        }
    }

    if (!expect_reply)
        return ok_json(json::object());

    // 传输失败但 body 里已经有完整响应:服务端发完不关流时 curl 会超时中断,
    // 这条响应其实还是可用的,先捞一次再判失败
    json out;
    bool parsed = false;

    if (looks_like_sse(header_of(res.headers, "content-type"), res.body))
        parsed = pick_sse_response(res.body, response_id(msg), out);
    else
    {
        out = json::parse(res.body, nullptr, false);
        parsed = !out.is_discarded() && is_response(out);
    }

    if (parsed)
        return ok_json(std::move(out));

    if (!res.ok)
        return make_error<json>(Err::Transport, "MCP 请求失败: " + res.error);

    return make_error<json>(Err::BadResponse,
                            "MCP 响应不是合法的 JSON-RPC 报文: " + res.body.substr(0, 200));
}

}  // namespace mcp
