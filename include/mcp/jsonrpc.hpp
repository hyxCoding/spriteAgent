#pragma once

#include <json.hpp>
#include <string>

#include "common/json_util.hpp"

// JSON-RPC 2.0 的最小实现:只做编解码和报文分类,不碰传输、不碰状态。
// HTTP 和 stdio 两条路共用同一份形状,所以只能是纯函数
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

// 带 result 或 error、且没有 method 的才是响应。
// 服务端发来的通知(tools/list_changed 之类)和反向请求(采样 / roots / elicitation)
// 都带 method,一律不当响应,由调用方丢弃 —— 本项目 capabilities 是空的,
// 真发来也不回
inline bool is_response(const nlohmann::json& j)
{
    return j.is_object() && j.contains("id") && !j.contains("method")
           && (j.contains("result") || j.contains("error"));
}

inline bool is_error_response(const nlohmann::json& j)
{
    return is_response(j) && j.contains("error");
}

// 响应里的 id 转成 int。缺失 / 不是整数 / 越界返回 -1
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
        return json_util::dump_safe(*it);

    std::string out;
    const auto code = it->find("code");
    if (code != it->end() && code->is_number_integer())
        out = "[" + std::to_string(code->get<int>()) + "] ";

    const auto msg = it->find("message");
    if (msg != it->end() && msg->is_string())
        out += msg->get<std::string>();

    if (out.empty())
        out = json_util::dump_safe(*it);
    return out;
}

}  // namespace mcp
