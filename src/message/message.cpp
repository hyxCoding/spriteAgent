#include "message/message.hpp"

#include <fstream>
#include <iterator>
#include <json.hpp>
#include <utility>

#include "encoding.hpp"

using msg::ContentPart;
using msg::Message;
using msg::ToolCall;

// ---------- Role 字符串 <-> 枚举 ----------
static std::optional<Role> role_from_string(const std::string& s)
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

// ---------- Role -> 字符串 ----------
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

// ---------- ContentPart::Type 字符串 <-> 枚举 ----------
// 只认 OpenAI 那套写法,别的一律当非法,免得脏 part 混进对话历史
bool part_type_from_string(const std::string& s, ContentPart::Type& out)
{
    if (s == "text")
    {
        out = ContentPart::Type::Text;
        return true;
    }
    if (s == "image_url")
    {
        out = ContentPart::Type::ImageUrl;
        return true;
    }
    if (s == "input_audio")
    {
        out = ContentPart::Type::Audio;
        return true;
    }
    return false;
}

const char* part_type_to_string(ContentPart::Type t)
{
    switch (t)
    {
    case ContentPart::Type::Text:
        return "text";
    case ContentPart::Type::ImageUrl:
        return "image_url";
    case ContentPart::Type::Audio:
        return "input_audio";
    }
    return "";
}

// ---------- data URL / mime 小工具 ----------
// "data:audio/wav;base64,xxxx" -> 只留 base64 部分(input_audio.data 要的是裸数据)
std::string strip_data_url(const std::string& s)
{
    if (s.compare(0, 5, "data:") != 0)
        return s;
    auto comma = s.find(',');
    if (comma == std::string::npos)
        return s;
    return s.substr(comma + 1);
}

// "audio/wav" -> "wav";取不到就拿 wav 兜底
std::string audio_format_from_mime(const std::string& mime)
{
    auto slash = mime.find('/');
    if (slash == std::string::npos || slash + 1 >= mime.size())
        return "wav";
    return mime.substr(slash + 1);
}

// ---------- 解析单个 ContentPart ----------
bool parse_content_part(const json& j, ContentPart& out)
{
    if (!j.is_object())
        return false;

    std::string type_str;
    if (!get_required(j, "type", type_str))
        return false;
    if (!part_type_from_string(type_str, out.type))
        return false;

    switch (out.type)
    {
    case ContentPart::Type::Text:
        // text part 必须带 text 字段,空串也算合法
        return get_required(j, "text", out.text);

    case ContentPart::Type::ImageUrl:
    {
        // {"type":"image_url","image_url":{"url":"...","detail":"auto"}}
        auto it = j.find("image_url");
        if (it == j.end() || !it->is_object())
            return false;
        if (!get_required(*it, "url", out.data))
            return false;
        if (!get_optional(*it, "detail", out.detail))
            return false;  // detail 可选
        return !out.data.empty();
    }

    case ContentPart::Type::Audio:
    {
        // {"type":"input_audio","input_audio":{"data":"<base64>","format":"wav"}}
        auto it = j.find("input_audio");
        if (it == j.end() || !it->is_object())
            return false;
        if (!get_required(*it, "data", out.data))
            return false;

        std::string fmt;
        if (!get_optional(*it, "format", fmt))
            return false;
        if (!fmt.empty())
            out.mime = "audio/" + fmt;  // 内部统一存成 mime,出去时再拆
        return !out.data.empty();
    }
    }
    return false;
}

// ---------- 解析 content:纯字符串和 part 数组两种写法都认 ----------
bool parse_content(const json& j, std::vector<ContentPart>& out)
{
    auto it = j.find("content");
    if (it == j.end() || it->is_null())
    {  // 可省略:assistant 只带 tool_calls 时就没 content
        out.clear();
        return true;
    }

    if (it->is_string())
    {
        ContentPart p{};
        p.type = ContentPart::Type::Text;
        p.text = it->get<std::string>();
        out.clear();
        out.push_back(std::move(p));
        return true;
    }

    if (!it->is_array())
        return false;  // 对象/数字之类一律当非法

    std::vector<ContentPart> tmp;
    tmp.reserve(it->size());
    for (const auto& item : *it)
    {
        ContentPart p{};
        if (!parse_content_part(item, p))
            return false;
        tmp.push_back(std::move(p));
    }
    out = std::move(tmp);
    return true;
}

// ---------- 消息里有没有实质内容:非空文本,或者图片/音频 ----------
bool has_content(const std::vector<ContentPart>& parts)
{
    for (const auto& p : parts)
    {
        if (p.type != ContentPart::Type::Text)
            return true;
        if (!p.text.empty())
            return true;
    }
    return false;
}

// ---------- 取 arguments ----------
// 标准是 JSON 字符串;个别实现直接给对象,统一存成字符串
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

    // 标准写法:{"id":"...","type":"function","function":{"name":"...","arguments":"{...}"}}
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
        // 兼容扁平写法:{"id":"...","name":"...","arguments":"..."}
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

// ---------- 单个 ContentPart -> json ----------
bool content_part_to_json(const ContentPart& p, json& out)
{
    switch (p.type)
    {
    case ContentPart::Type::Text:
        out = json{{"type", part_type_to_string(p.type)}, {"text", p.text}};
        return true;

    case ContentPart::Type::ImageUrl:
    {
        if (p.data.empty())
            return false;  // 没有 url 的图片 part 没法发
        json img = {{"url", p.data}};
        if (!p.detail.empty())
            img["detail"] = p.detail;
        out = json{{"type", part_type_to_string(p.type)}, {"image_url", std::move(img)}};
        return true;
    }

    case ContentPart::Type::Audio:
    {
        if (p.data.empty())
            return false;
        json audio = {{"data", strip_data_url(p.data)}, {"format", audio_format_from_mime(p.mime)}};
        out = json{{"type", part_type_to_string(p.type)}, {"input_audio", std::move(audio)}};
        return true;
    }
    }
    return false;
}

std::optional<Message> msg::json_to_message(const json& j)
{
    if (!j.is_object())
        return std::nullopt;

    Message tmp{};

    // 1) role:必填,字符串映射到枚举
    std::string role_str;
    if (!get_required(j, "role", role_str))
        return std::nullopt;
    auto role_opt = role_from_string(role_str);
    if (!role_opt)
        return std::nullopt;
    tmp.role = *role_opt;

    // 2) content:可选(有的 assistant 消息只带 tool_calls,content 为空)
    //    字符串会转成一个 Text part,数组会逐项解析
    if (!parse_content(j, tmp.parts))
        return std::nullopt;

    // 3) tool_calls:可选数组,仅 assistant 用
    if (j.contains("tool_calls") && !j["tool_calls"].is_null())
    {
        if (!parse_tool_calls(j["tool_calls"], tmp.tool_calls))
            return std::nullopt;
        if (tmp.role != Role::Assistant)
            return std::nullopt;  // 非 assistant 不该有 tool_calls
    }

    // 4) tool_call_id:可选,仅 tool 消息需要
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
        // assistant 允许 parts 或 tool_calls 至少有一个(空文本不算内容)
        if (!has_content(tmp.parts) && tmp.tool_calls.empty())
            return std::nullopt;
        break;
    case Role::System:
    case Role::User:
        if (!tmp.tool_calls.empty() || !tmp.tool_call_id.empty())
            return std::nullopt;
        break;
    }

    return tmp;  // 全部成功才提交,保证强异常安全
}

// ---------- 取纯文本 ----------
std::string msg::text_of(const Message& m)
{
    std::string s;
    for (const auto& p : m.parts)
    {
        if (p.type == ContentPart::Type::Text)
            s += p.text;
    }
    return s;
}

// ---------- 造一条纯文本消息 ----------
Message msg::make_text_message(Role role, std::string text)
{
    Message m{};
    m.role = role;
    ContentPart p{};
    p.type = ContentPart::Type::Text;
    p.text = std::move(text);
    m.parts.push_back(std::move(p));
    return m;
}

// ---------- Message -> json 对象 ----------
std::optional<json> msg::message_to_json(const Message& m)
{
    json j;
    j["role"] = role_to_string(m.role);

    // content:全是 text part 就压成一个字符串(老模型只认字符串),
    //          含图片/音频才写成 part 数组
    bool all_text = true;
    for (const auto& p : m.parts)
    {
        if (p.type != ContentPart::Type::Text)
        {
            all_text = false;
            break;
        }
    }

    if (all_text)
    {
        std::string s;
        for (const auto& p : m.parts)
            s += p.text;  // 多个 text part 直接首尾相接
        if (s.empty() && !m.tool_calls.empty())
        {
            j["content"] = nullptr;  // 只带 tool_calls 的 assistant,标准里 content 是 null
        }
        else
        {
            j["content"] = std::move(s);  // parts 为空时就是 ""
        }
    }
    else
    {
        json arr = json::array();
        for (const auto& p : m.parts)
        {
            json item;
            if (!content_part_to_json(p, item))
                return std::nullopt;
            arr.push_back(std::move(item));
        }
        j["content"] = std::move(arr);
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

// ---------- 系统提示词:统一从这里取 ----------
std::optional<Message> msg::get_system_prompt(const std::string& path)
{
    std::ifstream f(encoding::to_path(path));
    if (!f.is_open())
    {
        return std::nullopt;
    }

    auto j = json::parse(f, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        return std::nullopt;
    }

    // 文件结构:{"system_prompt": "多行文本"}
    std::string text;
    if (!get_required(j, "system_prompt", text))
    {
        return std::nullopt;
    }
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

    const json arr = json::parse(text, nullptr, false);
    if (arr.is_discarded() || !arr.is_array())
        return std::nullopt;

    std::vector<Message> out;
    out.reserve(arr.size());
    for (std::size_t i = 0; i < arr.size(); ++i)
    {
        auto m = json_to_message(arr[i]);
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
    json arr = json::array();
    for (std::size_t i = 0; i < msgs.size(); ++i)
    {
        if (msgs[i].role == Role::System)
            continue;
        auto jm = message_to_json(msgs[i]);
        if (!jm)
        {
            continue;
        }
        arr.push_back(std::move(*jm));
    }

    std::ofstream f(encoding::to_path(path), std::ios::binary | std::ios::trunc);
    if (!f.is_open())
        return false;

    const std::string text = arr.dump(4);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.put('\n');
    return static_cast<bool>(f);
}