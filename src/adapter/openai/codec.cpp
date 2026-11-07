#include "adapter/openai/codec.hpp"

#include <utility>

#include "message/message.hpp"

using nlohmann::json;

namespace adapter::openai
{

json encode_messages(const std::vector<msg::Message>& msgs)
{
    json arr = json::array();
    for (const auto& m : msgs)
    {
        auto jm = msg::message_to_json(m);
        if (!jm)
            continue;  // 非法 part(比如空 data 的图片)整条跳过，别把 null 塞进请求
        arr.push_back(std::move(*jm));
    }
    return arr;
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

    auto m = msg::json_to_message(choice["message"]);
    if (!m)
        return make_error<ChatResponse>(Err::BadResponse, "message 无法解析成内部类型");

    ChatResponse out;
    out.message = std::move(*m);
    out.usage = decode_usage(resp);
    if (choice.contains("finish_reason") && choice["finish_reason"].is_string())
        out.finish_reason = choice["finish_reason"].get<std::string>();
    return out;
}

}  // namespace adapter::openai
