#include "codec.hpp"

#include <utility>

using nlohmann::json;

namespace adapter::openai
{

using msg::Message;
using msg::ToolCall;

namespace
{

// ---------- Role 字符串 <-> 枚举 ----------
std::optional<Role> role_from_string(const std::string& s)
{
    if (s == "system")
        return Role::System;
    if (s == "user")
        return Role::User;
    if (s == "assistant")
        return Role::Assistant;
    if (s == "tool")
        return Role::Tool;
    return std::nullopt;
}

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
    return "unknown";
}

template <typename T>
bool get_required(const json& j, const char* key, T& out)
{
    auto it = j.find(key);
    if (it == j.end() || it->is_null())
        return false;
    try
    {
        out = it->get<T>();
    }
    catch (const json::exception&)
    {
        return false;
    }
    return true;
}

template <typename T>
bool get_optional(const json& j, const char* key, T& out)
{
    auto it = j.find(key);
    if (it == j.end() || it->is_null())
        return true;
    try
    {
        out = it->get<T>();
        return true;
    }
    catch (const json::exception&)
    {
        return false;
    }
}

// ---------- 解析 content ----------
// 标准写法是字符串；有的实现(以及开了多模态的历史)会写成 part 数组。
// 数组里只认 text part，图片/音频 part 直接丢掉 —— 图片数据不进上下文，
// 需要看图时是工具另外发起一次 vision 调用。
bool parse_content(const json& j, std::string& out)
{
    out.clear();

    auto it = j.find("content");
    if (it == j.end() || it->is_null())
        return true;  // 可省略：assistant 只带 tool_calls 时就没有 content

    if (it->is_string())
    {
        out = it->get<std::string>();
        return true;
    }

    if (!it->is_array())
        return false;  // 对象/数字之类一律当非法

    for (const auto& item : *it)
    {
        if (!item.is_object())
            return false;

        std::string type;
        if (!get_required(item, "type", type))
            return false;
        if (type != "text")
            continue;  // 非文本 part 跳过，不报错

        std::string text;
        if (!get_required(item, "text", text))
            return false;
        out += text;  // 多个 text part 首尾相接
    }
    return true;
}

// ---------- 取 arguments ----------
// 标准是 JSON 字符串；个别实现直接给对象，统一存成字符串
bool read_arguments(const json& j, std::string& out)
{
    auto it = j.find("arguments");
    if (it == j.end() || it->is_null())
        return false;

    if (it->is_string())
    {
        out = it->get<std::string>();
    }
    else
    {
        out = it->dump();
    }
    return true;
}

// ---------- 解析单个 ToolCall ----------
bool parse_tool_call(const json& j, ToolCall& tc)
{
    if (!j.is_object())
        return false;
    if (!get_required(j, "id", tc.id))
        return false;

    // 标准写法：{"id":"...","type":"function","function":{"name":"...","arguments":"{...}"}}
    auto fn = j.find("function");
    if (fn != j.end() && fn->is_object())
    {
        if (!get_required(*fn, "name", tc.name))
            return false;
        if (!read_arguments(*fn, tc.arguments))
            return false;
    }
    else
    {
        // 兼容扁平写法：{"id":"...","name":"...","arguments":"..."}
        if (!get_required(j, "name", tc.name))
            return false;
        if (!read_arguments(j, tc.arguments))
            return false;
    }

    return !tc.id.empty() && !tc.name.empty();
}

// ---------- 解析 tool_calls 数组 ----------
bool parse_tool_calls(const json& j, std::vector<ToolCall>& out)
{
    if (!j.is_array())
        return false;
    std::vector<ToolCall> tmp;
    tmp.reserve(j.size());
    for (const auto& item : j)
    {
        ToolCall tc;
        if (!parse_tool_call(item, tc))
            return false;
        tmp.push_back(std::move(tc));
    }
    out = std::move(tmp);
    return true;
}

}  // namespace

// ---------- json -> Message ----------
std::optional<Message> decode_message(const json& j)
{
    if (!j.is_object())
        return std::nullopt;

    Message tmp{};

    // 1) role：必填，字符串映射到枚举
    std::string role_str;
    if (!get_required(j, "role", role_str))
        return std::nullopt;
    auto role_opt = role_from_string(role_str);
    if (!role_opt)
        return std::nullopt;
    tmp.role = *role_opt;

    // 2) content：可选，压成一段纯文本
    if (!parse_content(j, tmp.text))
        return std::nullopt;

    // 3) tool_calls：可选数组，仅 assistant 用
    if (j.contains("tool_calls") && !j["tool_calls"].is_null())
    {
        if (tmp.role != Role::Assistant)
            return std::nullopt;  // 非 assistant 不该有 tool_calls

        if (!parse_tool_calls(j["tool_calls"], tmp.tool_calls))
            return std::nullopt;
    }

    // 4) tool_call_id：可选，仅 tool 消息需要
    if (!get_optional(j, "tool_call_id", tmp.tool_call_id))
        return std::nullopt;

    // 5) 角色相关的语义校验
    switch (tmp.role)
    {
    case Role::Tool:
        if (tmp.tool_call_id.empty())
            return std::nullopt;  // tool 消息必须带 id
        break;
    case Role::Assistant:
        // assistant 允许文字或 tool_calls 至少有一个（空文本不算内容）
        if (tmp.text.empty() && tmp.tool_calls.empty())
            return std::nullopt;
        break;
    case Role::System:
    case Role::User:
        if (!tmp.tool_calls.empty() || !tmp.tool_call_id.empty())
            return std::nullopt;
        break;
    }

    return tmp;  // 全部成功才提交，保证强异常安全
}

// ---------- Message -> json ----------
json encode_message(const Message& m)
{
    json j;
    j["role"] = role_to_string(m.role);

    if (m.text.empty() && !m.tool_calls.empty())
    {
        j["content"] = nullptr;  // 只带 tool_calls 的 assistant，标准里 content 是 null
    }
    else
    {
        j["content"] = m.text;  // 纯字符串，上下文里没有图片
    }

    // tool_calls：仅非空时输出
    if (!m.tool_calls.empty())
    {
        json arr = json::array();
        for (const auto& tc : m.tool_calls)
        {
            arr.push_back({
                {"id", tc.id},
                {"type", "function"},  // OpenAI 风格需要
                {
                    "function",
                    {
                        {"name", tc.name},
                        {"arguments", tc.arguments},  // 保持字符串原样
                    },
                },
            });
        }
        j["tool_calls"] = std::move(arr);
    }

    // tool_call_id：仅非空时输出
    if (!m.tool_call_id.empty())
    {
        j["tool_call_id"] = m.tool_call_id;
    }

    return j;
}

json encode_messages(const std::vector<Message>& msgs)
{
    json arr = json::array();
    for (const auto& m : msgs)
        arr.push_back(encode_message(m));
    return arr;
}

json encode_vision_message(const std::string& prompt, const std::string& image_url,
                           const std::string& detail)
{
    json img = {{"url", image_url}};
    if (!detail.empty())
        img["detail"] = detail;

    json content = json::array();
    if (!prompt.empty())
        content.push_back({{"type", "text"}, {"text", prompt}});
    content.push_back({{"type", "image_url"}, {"image_url", std::move(img)}});

    return json{{"role", "user"}, {"content", std::move(content)}};
}

json encode_tools(const std::vector<ToolSpec>& tools)
{
    json arr = json::array();
    for (const auto& t : tools)
    {
        auto params = json::parse(t.parameters, nullptr, false);
        if (params.is_discarded())
            continue;  // 注册时 schema 写错了，跳过这个工具别把脏数据发出去

        arr.push_back({
            {"type", "function"},
            {
                "function",
                {
                    {"name", t.name},
                    {"description", t.description},
                    {"parameters", std::move(params)},
                },
            },
        });
    }
    return arr;
}

Usage decode_usage(const json& resp)
{
    Usage u;

    auto usage = resp.find("usage");
    if (usage == resp.end() || !usage->is_object())
        return u;

    // 兼容个别实现把整数写成浮点(如 21.0)
    auto read = [&usage](const char* key) -> std::size_t
    {
        auto it = usage->find(key);
        if (it == usage->end())
            return 0;
        if (it->is_number_integer())
            return static_cast<std::size_t>(it->get<long long>());
        if (it->is_number_float())
            return static_cast<std::size_t>(it->get<double>());
        return 0;
    };

    u.input = read("prompt_tokens");
    u.output = read("completion_tokens");
    u.total = read("total_tokens");
    if (u.total == 0)
        u.total = u.input + u.output;  // 有些兼容实现只给前两个
    u.valid = (u.total != 0);
    return u;
}

Result<ChatResponse> decode_chat_response(const json& resp)
{
    if (!resp.contains("choices") || !resp["choices"].is_array() || resp["choices"].empty())
        return make_error<ChatResponse>(Err::BadResponse, "响应缺少 choices 数组");

    const json& choice = resp["choices"][0];
    if (!choice.is_object() || !choice.contains("message") || !choice["message"].is_object())
        return make_error<ChatResponse>(Err::BadResponse, "choices[0] 缺少 message");

    auto m = decode_message(choice["message"]);
    if (!m)
        return make_error<ChatResponse>(Err::BadResponse, "message 无法解析成内部类型");

    // 上层默认拿到的是 assistant 消息，这里先卡住，省得 Agent 再判断一次
    if (m->role != Role::Assistant)
        return make_error<ChatResponse>(Err::BadResponse, "响应里的 role 不是 assistant");

    ChatResponse out;
    out.message = std::move(*m);
    out.usage = decode_usage(resp);
    if (choice.contains("finish_reason") && choice["finish_reason"].is_string())
        out.finish_reason = choice["finish_reason"].get<std::string>();

    Result<ChatResponse> res;
    res.value = std::move(out);
    return res;
}

}  // namespace adapter::openai
