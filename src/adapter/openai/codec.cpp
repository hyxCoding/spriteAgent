#include "codec.hpp"

#include <utility>

#include "common/json_util.hpp"
#include "common/text.hpp"

using nlohmann::json;

namespace adapter::openai
{

using msg::Message;
using msg::ToolCall;

namespace
{

// ---------- 解析 content ----------
// 标准写法是字符串,有的实现会写成 part 数组。数组里只认 text part,
// 图片 / 音频 part 丢掉 —— 需要看图时是工具另发一次 vision 调用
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
        if (!json_util::get_str(item, "type", type))
            return false;
        if (type != "text")
            continue;  // 非文本 part 跳过，不报错

        std::string text;
        if (!json_util::get_str(item, "text", text))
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
    if (!json_util::get_str(j, "id", tc.id))
        return false;

    // 标准写法：{"id":"...","type":"function","function":{"name":"...","arguments":"{...}"}}
    auto fn = j.find("function");
    if (fn != j.end() && fn->is_object())
    {
        if (!json_util::get_str(*fn, "name", tc.name))
            return false;
        if (!read_arguments(*fn, tc.arguments))
            return false;
    }
    else
    {
        // 兼容扁平写法：{"id":"...","name":"...","arguments":"..."}
        if (!json_util::get_str(j, "name", tc.name))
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
    if (!json_util::get_str(j, "role", role_str))
        return std::nullopt;
    if (!msg::role_from_string(role_str, tmp.role))
        return std::nullopt;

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
    if (!json_util::get_str_opt(j, "tool_call_id", tmp.tool_call_id))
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
    j["role"] = msg::role_to_string(m.role);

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

json encode_vision_message(const std::string& prompt,
                           const std::string& image_url,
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
        // parameters 在注册时已经 parse 过并校验过形状,这里直接塞
        arr.push_back({
            {"type", "function"},
            {
                "function",
                {
                    {"name", t.name},
                    {"description", t.description},
                    {"parameters", t.parameters},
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

// ---------- 流式解析 ----------

StreamDecoder::StreamDecoder(std::function<void(const std::string&)> on_reasoning)
    : m_on_reasoning(std::move(on_reasoning))
{
}

void StreamDecoder::feed(std::string_view raw)
{
    if (!m_error.empty())
        return;  // 已经坏了,后面的帧不再拼

    m_pending.append(raw.data(), raw.size());

    // 按 '\n' 切行,最后一段可能只有半行,留到下次
    std::size_t begin = 0;
    while (true)
    {
        const std::size_t nl = m_pending.find('\n', begin);
        if (nl == std::string::npos)
            break;

        std::string line = m_pending.substr(begin, nl - begin);
        begin = nl + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();  // CRLF
        handle_line(line);
    }
    m_pending.erase(0, begin);
}

void StreamDecoder::handle_line(const std::string& line)
{
    if (line.empty() || line[0] == ':')
        return;  // 空行 / 心跳注释

    // 只认 data 行,event: / id: 用不上
    if (line.rfind("data:", 0) != 0)
        return;

    std::string data = line.substr(5);
    if (!data.empty() && data.front() == ' ')
        data.erase(0, 1);  // "data: {json}" 和 "data:{json}" 都有
    handle_frame(data);
}

void StreamDecoder::handle_frame(const std::string& data)
{
    if (data.empty() || data == "[DONE]")
        return;

    const json j = json::parse(data, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        // 坏帧说明流已经破了,继续拼只会得到一条看着完整、实际残缺的消息,
        // 而这条消息会被写进上下文
        m_error = "流式帧解析失败: " + text::clip_mark(data, 200, "...");
        return;
    }

    // usage 帧通常在最后,没有 choices
    const Usage u = decode_usage(j);
    if (u.valid)
        m_usage = u;

    const auto choices = j.find("choices");
    if (choices == j.end() || !choices->is_array() || choices->empty())
        return;

    const json& choice = (*choices)[0];
    if (!choice.is_object())
        return;

    std::string finish;
    if (json_util::get_str_opt(choice, "finish_reason", finish) && !finish.empty())
        m_finish_reason = finish;

    const auto delta = choice.find("delta");
    if (delta == choice.end() || !delta->is_object())
        return;

    // 正文只攒不回调,攒完随 ChatResponse 返回
    std::string piece;
    if (json_util::get_str_opt(*delta, "content", piece) && !piece.empty())
        m_text += piece;

    // 思考过程边生成边回调。DeepSeek / QwQ 用 reasoning_content,有的网关叫 reasoning
    std::string reasoning;
    if (!json_util::get_str_opt(*delta, "reasoning_content", reasoning) || reasoning.empty())
    {
        reasoning.clear();
        json_util::get_str_opt(*delta, "reasoning", reasoning);
    }
    if (!reasoning.empty() && m_on_reasoning)
        m_on_reasoning(reasoning);

    const auto tcs = delta->find("tool_calls");
    if (tcs != delta->end() && tcs->is_array())
        merge_tool_calls(*tcs);
}

void StreamDecoder::merge_tool_calls(const json& arr)
{
    for (const auto& item : arr)
    {
        // 单次调用 index 恒为 0;一次调多个时是 0/1/2 且各帧交错到达,
        // 不分组的话多个工具的 arguments 会串成一个坏 JSON
        int index = 0;
        json_util::get_int_opt(item, "index", index);
        if (index < 0)
            continue;  // 只有服务端发脏数据才会是负数,挡住 resize 撑爆

        if (static_cast<std::size_t>(index) >= m_calls.size())
            m_calls.resize(static_cast<std::size_t>(index) + 1);

        ToolCall& slot = m_calls[static_cast<std::size_t>(index)];

        // id / name 只在首帧出现,get_str_opt 缺字段时不动 out,直接传成员即可
        json_util::get_str_opt(item, "id", slot.id);

        // 标准写法嵌在 function 里,扁平写法直接放外面
        const auto fn = item.find("function");
        const json& body = (fn != item.end() && fn->is_object()) ? *fn : item;
        json_util::get_str_opt(body, "name", slot.name);

        std::string args;
        json_util::get_str_opt(body, "arguments", args);
        slot.arguments += args;  // 参数是碎片,必须追加
    }
}

Result<ChatResponse> StreamDecoder::finish()
{
    if (!m_error.empty())
        return make_error<ChatResponse>(Err::BadResponse, m_error);

    // 最后一行可能没有换行结尾
    if (!m_pending.empty())
    {
        std::string line = std::move(m_pending);
        m_pending.clear();
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        handle_line(line);
    }

    if (!m_error.empty())
        return make_error<ChatResponse>(Err::BadResponse, m_error);

    // 只出现过 index 没有 name 的空槽,丢掉
    std::vector<ToolCall> calls;
    calls.reserve(m_calls.size());
    for (auto& tc : m_calls)
    {
        if (!tc.name.empty())
            calls.push_back(std::move(tc));
    }

    if (m_text.empty() && calls.empty())
        return make_error<ChatResponse>(Err::BadResponse, "流式响应没有解析出任何内容");

    ChatResponse out;
    out.message.role = Role::Assistant;  // 流式帧里 role 只在首帧出现,这里直接定死
    out.message.text = std::move(m_text);
    out.message.tool_calls = std::move(calls);
    out.usage = m_usage;
    out.finish_reason = std::move(m_finish_reason);
    return make_value(std::move(out));
}

}  // namespace adapter::openai
