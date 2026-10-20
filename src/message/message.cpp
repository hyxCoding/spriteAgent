#include "message/message.hpp"
#include <json.hpp>
#include <optional>

using msg::ToolCall;
using msg::Message;


// ---------- Role 字符串 <-> 枚举 ----------
static std::optional<Role> role_from_string(const std::string& s) {
    if (s == "system")    return Role::System;
    if (s == "user")      return Role::User;
    if (s == "assistant") return Role::Assistant;
    if (s == "tool")      return Role::Tool;
    return std::nullopt;
}

// ---------- 辅助：安全取必填/可选字段 ----------
namespace {

template <typename T>
bool get_required(const json& j, const char* key, T& out) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return false;
    try { out = it->get<T>(); } catch (const json::exception&) { return false; }
    return true;
}

template <typename T>
bool get_optional(const json& j, const char* key, T& out) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return true;
    try { out = it->get<T>(); return true; } catch (const json::exception&) { return false; }
}

// ---------- 解析单个 ToolCall ----------
bool parse_tool_call(const json& j, ToolCall& tc) {
    if (!j.is_object()) return false;
    if (!get_required(j, "id", tc.id))             return false;
    if (!get_required(j, "name", tc.name))         return false;

    // arguments 模型给的是 JSON 字符串,但也兼容直接给对象/数组的情况
    auto it = j.find("arguments");
    if (it == j.end() || it->is_null()) return false;
    if (it->is_string()) {
        tc.arguments = it->get<std::string>();
    } else {
        return false;
    }

    return !tc.id.empty() && !tc.name.empty();
}

// ---------- 解析 tool_calls 数组 ----------
bool parse_tool_calls(const json& j, std::vector<ToolCall>& out) {
    if (!j.is_array()) return false;
    std::vector<ToolCall> tmp;
    tmp.reserve(j.size());
    for (const auto& item : j) {
        ToolCall tc;
        if (!parse_tool_call(item, tc)) return false;
        tmp.push_back(std::move(tc));
    }
    out = std::move(tmp);
    return true;
}

} // namespace

// ---------- 主函数 ----------
std::optional<Message> msg::json_to_message(const json& j) {
    if (!j.is_object()) return std::nullopt;

    Message tmp{};

    // 1) role:必填,字符串映射到枚举
    std::string role_str;
    if (!get_required(j, "role", role_str)) return std::nullopt;
    auto role_opt = role_from_string(role_str);
    if (!role_opt) return std::nullopt;
    tmp.role = *role_opt;

    // 2) content:可选(有的 assistant 消息只带 tool_calls,content 为空)
    if (!get_optional(j, "content", tmp.content)) return std::nullopt;

    // 3) tool_calls:可选数组,仅 assistant 用
    if (j.contains("tool_calls") && !j["tool_calls"].is_null()) {
        if (!parse_tool_calls(j["tool_calls"], tmp.tool_calls)) return std::nullopt;
        if (tmp.role != Role::Assistant) return std::nullopt;  // 非 assistant 不该有 tool_calls
    }

    // 4) tool_call_id:可选,仅 tool 消息需要
    if (!get_optional(j, "tool_call_id", tmp.tool_call_id)) return std::nullopt;

    // 5) 角色相关的语义校验
    switch (tmp.role) {
        case Role::Tool:
            if (tmp.tool_call_id.empty()) return std::nullopt;   // tool 消息必须带 id
            break;
        case Role::Assistant:
            // assistant 允许 content 或 tool_calls 至少有一个
            if (tmp.content.empty() && tmp.tool_calls.empty()) return std::nullopt;
            break;
        case Role::System:
        case Role::User:
            if (!tmp.tool_calls.empty() || !tmp.tool_call_id.empty()) return std::nullopt;
            break;
    }

    return tmp;   // 全部成功才提交,保证强异常安全
}

// ---------- Role -> 字符串 ----------
const char* role_to_string(Role r) {
    switch (r) {
        case Role::System:    return "system";
        case Role::User:      return "user";
        case Role::Assistant: return "assistant";
        case Role::Tool:      return "tool";
    }
    return "unknown";
}

// ---------- Message -> json 对象 ----------
std::optional<json> msg::message_to_json(const Message& m) {
    json j;
    j["role"] = role_to_string(m.role);

    j["content"] = m.content;
    
    // tool_calls：仅非空时输出
    if (!m.tool_calls.empty()) {
        json arr = json::array();
        for (const auto& tc : m.tool_calls) {
            arr.push_back({
                {"id", tc.id},
                {"type", "function"},              // OpenAI 风格需要
                {"function", {
                    {"name", tc.name},
                    {"arguments", tc.arguments}    // 保持字符串原样
                }}
            });
        }
        j["tool_calls"] = std::move(arr);
    }

    // tool_call_id：仅非空时输出
    if (!m.tool_call_id.empty()) {
        j["tool_call_id"] = m.tool_call_id;
    }

    return j;
}
