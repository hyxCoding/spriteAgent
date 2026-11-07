#include "message/message.hpp"

#include <fstream>
#include <iterator>
#include <json.hpp>
#include <utility>

#include "encoding.hpp"

using msg::Message;
using msg::ToolCall;

// 对话历史的落盘格式：msg::Message 的直译，纯文本。
//   * 不出现 content / parts / image_url 这类某个协议的说法；
//   * 不存图片、音频的数据 —— 上下文里本来就只有文字；
//   * 因此换协议、换模型，之前存的历史文件照样读得回来。
namespace
{

constexpr int kIndent = 4;

// ---------- Role ----------
const char* role_to_string(Role r)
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
    return "";
}

bool role_from_string(const std::string& s, Role& out)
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

// ---------- 取值小工具 ----------
bool get_string(const nlohmann::json& j, const char* key, std::string& out)
{
    auto it = j.find(key);
    if (it == j.end() || !it->is_string())
        return false;
    out = it->get<std::string>();
    return true;
}

void get_optional_string(const nlohmann::json& j, const char* key, std::string& out)
{
    auto it = j.find(key);
    if (it != j.end() && it->is_string())
        out = it->get<std::string>();
}

// ---------- 单条消息 ----------
nlohmann::json message_to_json(const Message& m)
{
    nlohmann::json j = {{"role", role_to_string(m.role)}};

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

std::optional<Message> message_from_json(const nlohmann::json& j)
{
    if (!j.is_object())
        return std::nullopt;

    Message m{};

    std::string role_str;
    if (!get_string(j, "role", role_str))
        return std::nullopt;
    if (!role_from_string(role_str, m.role))
        return std::nullopt;

    get_optional_string(j, "text", m.text);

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
            if (!get_string(item, "id", tc.id) || !get_string(item, "name", tc.name))
                return std::nullopt;
            if (tc.id.empty() || tc.name.empty())
                return std::nullopt;
            get_optional_string(item, "arguments", tc.arguments);
            m.tool_calls.push_back(std::move(tc));
        }
    }

    get_optional_string(j, "tool_call_id", m.tool_call_id);
    if (m.role == Role::Tool && m.tool_call_id.empty())
        return std::nullopt;  // tool 消息必须带 id

    // 一条消息至少要有文字或工具调用
    if (m.text.empty() && m.tool_calls.empty())
        return std::nullopt;

    return m;
}

}  // namespace

// ---------- 造一条纯文本消息 ----------
Message msg::make_text_message(Role role, std::string text)
{
    Message m{};
    m.role = role;
    m.text = std::move(text);
    return m;
}

// ---------- 系统提示词:统一从这里取 ----------
std::optional<Message> msg::get_system_prompt(const std::string& path)
{
    std::ifstream f(encoding::to_path(path));
    if (!f.is_open())
    {
        return std::nullopt;
    }

    const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        return std::nullopt;
    }

    // 文件结构:{"system_prompt": "多行文本"}
    auto it = j.find("system_prompt");
    if (it == j.end() || !it->is_string())
    {
        return std::nullopt;
    }

    std::string text = it->get<std::string>();
    if (text.empty())
    {
        return std::nullopt;
    }

    return make_text_message(Role::System, std::move(text));
}

// ---------- 读对话历史 ----------
// 整个文件就是一个 JSON 数组 [{...},{...}]。文件为空当作没有历史。
std::optional<std::vector<Message>> msg::load_conversation_history(const std::string& path)
{
    std::ifstream f(encoding::to_path(path), std::ios::binary);
    if (!f.is_open())
        return std::nullopt;

    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (text.empty())
        return std::vector<Message>{};

    const nlohmann::json arr = nlohmann::json::parse(text, nullptr, false);
    if (arr.is_discarded() || !arr.is_array())
        return std::nullopt;

    std::vector<Message> out;
    out.reserve(arr.size());
    for (const auto& item : arr)
    {
        auto m = message_from_json(item);
        if (!m)
        {
            continue;
        }
        out.push_back(std::move(*m));
    }
    if (out.empty() && !arr.empty())
        return std::nullopt;  // 一条都没成功

    return out;
}

// ---------- 写对话历史 ----------
// 写成标准 JSON 数组,整个文件一份文档。序列化不出来的消息跳过并提示,不影响其余。
bool msg::save_conversation_history(const std::vector<Message>& msgs, const std::string& path)
{
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& m : msgs)
    {
        if (m.role == Role::System)
            continue;
        arr.push_back(message_to_json(m));
    }

    std::ofstream f(encoding::to_path(path), std::ios::binary | std::ios::trunc);
    if (!f.is_open())
        return false;

    const std::string text = arr.dump(kIndent);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.put('\n');
    return static_cast<bool>(f);
}
