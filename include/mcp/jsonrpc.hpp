#pragma once

#include <json.hpp>
#include <string>

// JSON-RPC 2.0 的最小实现。这里只做编解码和报文分类,不碰传输、不碰状态 ——
// HTTP 和 stdio 两条路必须共用同一份形状,所以只能是纯函数
namespace mcp
{

inline nlohmann::json make_request(int id, const std::string& method, const nlohmann::json& params)
{
    nlohmann::json j = {{"jsonrpc", "2.0"}, {"id", id}, {"method", method}};
    if (!params.is_null())
        j["params"] = params;
    return j;
}

inline nlohmann::json make_notification(const std::string& method, const nlohmann::json& params)
{
    nlohmann::json j = {{"jsonrpc", "2.0"}, {"method", method}};
    if (!params.is_null())
        j["params"] = params;
    return j;
}

// 带 result 或 error、且没有 method 的才是响应
inline bool is_response(const nlohmann::json& j)
{
    return j.is_object() && j.contains("id") && !j.contains("method")
           && (j.contains("result") || j.contains("error"));
}

inline bool is_error_response(const nlohmann::json& j)
{
    return is_response(j) && j.contains("error");
}

// 通知:有 method 没 id。服务端会发 notifications/tools/list_changed 这类,
// 读的时候要能认出来并跳过,不能当成响应
inline bool is_notification(const nlohmann::json& j)
{
    return j.is_object() && j.contains("method") && !j.contains("id");
}

// 服务端反向请求(采样 / roots / elicitation):有 method 也有 id。
// 本项目的 capabilities 是空的,服务端不该发这类;真发来就丢掉,不回也不处理
inline bool is_server_request(const nlohmann::json& j)
{
    return j.is_object() && j.contains("method") && j.contains("id");
}

// 响应里的 id 转成 int。拿不到(缺失 / 不是整数 / 越界)返回 -1
inline int response_id(const nlohmann::json& j)
{
    const auto it = j.find("id");
    if (it == j.end() || !it->is_number_integer())
        return -1;

    const long long v = it->get<long long>();
    if (v < 0 || v > 0x7fffffffLL)
        return -1;
    return static_cast<int>(v);
}

// {"error":{"code":-32601,"message":"..."}} -> "[-32601] Method not found"
inline std::string error_text(const nlohmann::json& j)
{
    const auto it = j.find("error");
    if (it == j.end())
        return std::string();

    if (!it->is_object())
        return it->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

    std::string out;
    const auto code = it->find("code");
    if (code != it->end() && code->is_number_integer())
        out = "[" + std::to_string(code->get<int>()) + "] ";

    const auto msg = it->find("message");
    if (msg != it->end() && msg->is_string())
        out += msg->get<std::string>();

    if (out.empty())
        out = it->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    return out;
}

}  // namespace mcp
