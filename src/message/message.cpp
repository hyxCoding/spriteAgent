#include "message/message.hpp"

#include <utility>

#include "common/json_util.hpp"
#include "message/codec.hpp"

using msg::Message;
using msg::ToolCall;

// ---------- Role ----------
const char* msg::role_to_string(Role r)
{
    switch (r)
    {
    case Role::System:
        return "system";
    case Role::User:
        return "user";
    case Role::Assistant:
        return "assistant";
    case Role::Tool:
        return "tool";
    }
    return "unknown";
}

bool msg::role_from_string(const std::string& s, Role& out)
{
    if (s == "system")
    {
        out = Role::System;
        return true;
    }
    if (s == "user")
    {
        out = Role::User;
        return true;
    }
    if (s == "assistant")
    {
        out = Role::Assistant;
        return true;
    }
    if (s == "tool")
    {
        out = Role::Tool;
        return true;
    }
    return false;
}

// ---------- 单条消息 ----------
nlohmann::json msg::message_to_json(const Message& m)
{
    nlohmann::json j = {{"role", msg::role_to_string(m.role)}};

    if (!m.text.empty())
        j["text"] = m.text;

    if (!m.tool_calls.empty())
    {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& tc : m.tool_calls)
            arr.push_back({{"id", tc.id}, {"name", tc.name}, {"arguments", tc.arguments}});
        j["tool_calls"] = std::move(arr);
    }

    if (!m.tool_call_id.empty())
        j["tool_call_id"] = m.tool_call_id;

    return j;
}

std::optional<Message> msg::message_from_json(const nlohmann::json& j)
{
    if (!j.is_object())
        return std::nullopt;

    Message m{};

    std::string role_str;
    if (!json_util::get_str(j, "role", role_str))
        return std::nullopt;
    if (!msg::role_from_string(role_str, m.role))
        return std::nullopt;

    if (!json_util::get_str_opt(j, "text", m.text))
        return std::nullopt;

    auto calls = j.find("tool_calls");
    if (calls != j.end() && !calls->is_null())
    {
        if (!calls->is_array() || m.role != Role::Assistant)
            return std::nullopt;  // 只有 assistant 能带 tool_calls

        for (const auto& item : *calls)
        {
            if (!item.is_object())
                return std::nullopt;

            ToolCall tc;
            if (!json_util::get_str(item, "id", tc.id)
                || !json_util::get_str(item, "name", tc.name))
                return std::nullopt;
            if (tc.id.empty() || tc.name.empty())
                return std::nullopt;
            if (!json_util::get_str_opt(item, "arguments", tc.arguments))
                return std::nullopt;
            m.tool_calls.push_back(std::move(tc));
        }
    }

    if (!json_util::get_str_opt(j, "tool_call_id", m.tool_call_id))
        return std::nullopt;
    if (m.role == Role::Tool && m.tool_call_id.empty())
        return std::nullopt;  // tool 消息必须带 id

    // 一条消息至少要有文字或工具调用
    if (m.text.empty() && m.tool_calls.empty())
        return std::nullopt;

    return m;
}

// ---------- 整段消息 ----------
nlohmann::json msg::messages_to_json(const std::vector<Message>& msgs, bool skip_system)
{
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& m : msgs)
    {
        if (skip_system && m.role == Role::System)
            continue;
        arr.push_back(message_to_json(m));
    }
    return arr;
}

std::optional<std::vector<Message>> msg::messages_from_json(const nlohmann::json& arr)
{
    if (!arr.is_array())
        return std::nullopt;

    std::vector<Message> out;
    out.reserve(arr.size());
    for (const auto& item : arr)
    {
        auto m = message_from_json(item);
        if (!m)
            return std::nullopt;  // 严格:一条坏了整段都不要
        out.push_back(std::move(*m));
    }
    return out;
}

// ---------- 造一条纯文本消息 ----------
Message msg::make_text_message(Role role, std::string text)
{
    Message m{};
    m.role = role;
    m.text = std::move(text);
    return m;
}
