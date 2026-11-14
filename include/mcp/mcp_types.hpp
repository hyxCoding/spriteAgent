#pragma once

#include <json.hpp>
#include <string>
#include <utility>
#include <vector>

// MCP 这边的纯数据类型。不碰传输、不碰 JSON-RPC,只描述"配了什么"和"拿到了什么"
namespace mcp
{

enum class TransportKind
{
    Http,   // Streamable HTTP(本期)
    Stdio,  // 起子进程(以后加,配置字段已经预留)
};

// 一个 server 的连接状态。Failed 不会自动重试,要 /mcp enable 或 /mcp reload
enum class ConnState
{
    Disabled,    // 配置里 enabled=false
    Idle,        // 已配置,还没连(懒连接)
    Connecting,  // 正在 initialize
    Ready,       // 可用
    Failed,      // 连不上或中途挂了
};

inline const char* to_string(ConnState s)
{
    switch (s)
    {
    case ConnState::Disabled:
        return "disabled";
    case ConnState::Idle:
        return "idle";
    case ConnState::Connecting:
        return "connecting";
    case ConnState::Ready:
        return "ready";
    case ConnState::Failed:
        return "failed";
    }
    return "unknown";
}

struct ServerConfig
{
    std::string name;
    TransportKind kind = TransportKind::Http;
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;  // 原样发,Authorization 放这
    bool enabled = true;
    int timeout_ms = 60000;

    // ---------- stdio 预留 ----------
    // 现在只解析不使用,等 transport_stdio 加进来时不用再动配置格式
    std::string command;
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> env;
};

// 一个 MCP 工具。registered 是给模型看的名字(mcp__server__tool),
// name 是服务端原名,调用时传的是后者
struct ToolDef
{
    std::string name;
    std::string registered;
    std::string description;
    nlohmann::json schema;  // inputSchema 原文,已是解析好的对象
};

}  // namespace mcp
