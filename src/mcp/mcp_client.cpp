#include "mcp/mcp_client.hpp"

#include <cstddef>
#include <utility>

#include "encoding.hpp"
#include "json_util.hpp"
#include "mcp/jsonrpc.hpp"

namespace mcp
{

using adapter::Err;
using adapter::make_error;
using nlohmann::json;

namespace
{

// 单次工具结果上限。MCP 工具可能吐一整页日志,不截断会把上下文撑爆
constexpr std::size_t kMaxToolText = 32 * 1024;

// 分页硬上限。服务端回 nextCursor 就继续要,但别让一个坏 server 把循环拖死
constexpr int kMaxToolPages = 20;

std::string human_size(std::size_t n)
{
    if (n < 1024)
        return std::to_string(n) + " B";
    if (n < 1024 * 1024)
        return std::to_string(n / 1024) + " KB";
    return std::to_string(n / (1024 * 1024)) + " MB";
}

// tools/call 的结果归一化成一段文本。
// 图片 / 音频不塞 base64 —— 一张图几百 KB,进上下文既没用又贵,只写一句说明。
// is_error 由调用方带出去映射成 Err::ToolFailed:前缀 "错误:" 由 Agent 统一加,
// 这里不再自己拼(拼了就等于把失败状态编码进文本,和内置工具两套判断)
std::string normalize_result(const json& result, bool& is_error)
{
    std::string text;
    is_error = false;

    if (result.contains("isError") && result["isError"].is_boolean())
        is_error = result["isError"].get<bool>();

    if (result.contains("content") && result["content"].is_array())
    {
        for (const auto& item : result["content"])
        {
            if (!item.is_object())
            {
                text += item.dump(-1, ' ', false, json::error_handler_t::replace);
                text.push_back('\n');
                continue;
            }

            // get_str_opt 系列一律不抛:服务端给的 content 项形状不可信
            std::string type;
            json_util::get_str_opt(item, "type", type);

            if (type == "text" && item.contains("text") && item["text"].is_string())
            {
                text += item["text"].get<std::string>();
            }
            else if (type == "image" || type == "audio")
            {
                std::string mime = "?";
                json_util::get_str_opt(item, "mimeType", mime);

                std::size_t bytes = 0;
                if (item.contains("data") && item["data"].is_string())
                    bytes = item["data"].get<std::string>().size();
                text += "[" + type + " " + mime + ", " + human_size(bytes) + ", 已省略]";
            }
            else if (type == "resource")
            {
                std::string uri;
                if (item.contains("resource") && item["resource"].is_object())
                    json_util::get_str_opt(item["resource"], "uri", uri);
                text += "[资源 " + (uri.empty() ? std::string("(无 uri)") : uri) + "]";
            }
            else
            {
                text += item.dump(-1, ' ', false, json::error_handler_t::replace);
            }
            text.push_back('\n');
        }
    }
    else if (result.contains("structuredContent"))
    {
        text = result["structuredContent"].dump(2, ' ', false, json::error_handler_t::replace);
    }
    else
    {
        text = result.dump(2, ' ', false, json::error_handler_t::replace);
    }

    while (!text.empty() && text.back() == '\n')
        text.pop_back();

    if (text.empty())
        text = "(MCP 工具没有返回内容)";

    if (text.size() > kMaxToolText)
    {
        text = encoding::clip_utf8(text, kMaxToolText);
        text += "\n...[已截断,仅保留前 " + std::to_string(kMaxToolText) + " 字节]";
    }

    return text;
}

}  // namespace

McpClient::McpClient(ServerConfig cfg, std::unique_ptr<ITransport> transport)
    : m_cfg(std::move(cfg)), m_transport(std::move(transport))
{
}

McpClient::~McpClient()
{
    if (m_transport)
        m_transport->close();
}

void McpClient::fail(const std::string& why)
{
    m_state = ConnState::Failed;
    m_last_error = why;
}

bool McpClient::connect()
{
    if (m_state == ConnState::Ready && m_transport && m_transport->alive())
        return true;

    m_state = ConnState::Connecting;
    m_last_error.clear();

    std::string err;
    if (!m_transport || !m_transport->start(err))
    {
        fail(err.empty() ? "MCP 传输启动失败" : err);
        return false;
    }

    const json params = {
        {"protocolVersion", "2025-06-18"},
        {"capabilities", json::object()},
        {"clientInfo", {{"name", "spriteAgent"}, {"version", "0.1.0"}}},
    };

    // initialize 要建会话,远程服务还可能初始化上下文,给两倍时间
    const int base_ms = (m_cfg.timeout_ms > 0) ? m_cfg.timeout_ms : 60000;
    const int init_ms = (base_ms > 150000) ? base_ms : base_ms * 2;

    auto res = rpc("initialize", params, init_ms);
    if (!res)
    {
        fail(res.detail);
        return false;
    }

    // 服务端回的 protocolVersion 不校验:版本号不一致时多数实现仍能工作,
    // 硬拦反而会把本来能用的情况挡掉

    // 握手第二步是通知,没有回复
    std::string nerr;
    if (!m_transport->notify(make_notification("notifications/initialized", json::object()), nerr))
    {
        fail(nerr.empty() ? "发送 notifications/initialized 失败" : nerr);
        return false;
    }

    m_state = ConnState::Ready;
    return true;
}

bool McpClient::list_tools(std::vector<ToolDef>& out)
{
    out.clear();

    if (m_state != ConnState::Ready)
        return false;

    json params = json::object();
    std::string cursor;

    for (int page = 0; page < kMaxToolPages; ++page)
    {
        if (!cursor.empty())
            params["cursor"] = cursor;

        auto res = rpc("tools/list", params, m_cfg.timeout_ms);
        if (!res)
        {
            fail(res.detail);
            out.clear();
            return false;
        }

        const json& r = res.value;
        if (r.contains("tools") && r["tools"].is_array())
        {
            for (const auto& t : r["tools"])
            {
                if (!t.is_object())
                    continue;

                ToolDef def;
                if (!t.contains("name") || !t["name"].is_string())
                    continue;
                def.name = t["name"].get<std::string>();
                if (def.name.empty())
                    continue;

                if (t.contains("description") && t["description"].is_string())
                    def.description = t["description"].get<std::string>();

                // inputSchema 直接当 ToolSpec::parameters 用,形状和内置工具一致。
                // 不是对象的(有的 server 会给 null)就留空,由 registry 补默认
                if (t.contains("inputSchema") && t["inputSchema"].is_object())
                    def.schema = t["inputSchema"];
                out.push_back(std::move(def));
            }
        }

        cursor.clear();
        if (r.contains("nextCursor") && r["nextCursor"].is_string())
            cursor = r["nextCursor"].get<std::string>();
        if (cursor.empty())
            break;
    }
    return true;
}

adapter::Result<std::string> McpClient::call_tool(const std::string& name,
                                                  const std::string& args_json)
{
    if (m_state != ConnState::Ready)
    {
        return make_error<std::string>(Err::Transport,
                                       "MCP server " + m_cfg.name + " 当前不可用"
                                           + (m_last_error.empty() ? "" : ": " + m_last_error));
    }

    json args = json::parse(args_json.empty() ? "{}" : args_json, nullptr, false);
    if (args.is_discarded() || !args.is_object())
    {
        return make_error<std::string>(
            Err::BadResponse, "工具参数必须是 JSON 对象,收到: " + args_json.substr(0, 200));
    }

    const json params = {{"name", name}, {"arguments", args}};
    auto res = rpc("tools/call", params, m_cfg.timeout_ms);
    if (!res)
    {
        // 传输层挂了就别让上层继续用这个连接,标 Failed 等 /mcp reload
        if (res.err == Err::Transport)
            fail(res.detail);

        adapter::Result<std::string> out;
        out.err = res.err;
        out.detail = res.detail;
        return out;
    }

    bool is_error = false;
    std::string text = normalize_result(res.value, is_error);

    // MCP 的 isError 是协议级布尔,直接映射成失败状态。
    // 以前是往文本前面拼 "错误:",上层只能靠字符串前缀反推
    if (is_error)
        return make_error<std::string>(Err::ToolFailed, std::move(text));

    adapter::Result<std::string> out;
    out.value = std::move(text);
    return out;
}

void McpClient::reset()
{
    if (m_transport)
        m_transport->close();

    m_state = ConnState::Idle;
    m_last_error.clear();
    m_next_id = 1;
}

adapter::Result<json> McpClient::rpc(const std::string& method, const json& params, int timeout_ms)
{
    if (!m_transport || !m_transport->alive())
        return make_error<json>(Err::Transport, "MCP server " + m_cfg.name + " 的连接不可用");

    auto res = m_transport->request(make_request(m_next_id++, method, params), timeout_ms);
    if (!res)
        return res;

    if (is_error_response(res.value))
        return make_error<json>(Err::BadResponse, method + " 失败: " + error_text(res.value));

    const auto it = res.value.find("result");
    if (it == res.value.end())
        return make_error<json>(Err::BadResponse, method + " 的响应里没有 result 字段");

    adapter::Result<json> out;
    out.value = *it;
    return out;
}

}  // namespace mcp
