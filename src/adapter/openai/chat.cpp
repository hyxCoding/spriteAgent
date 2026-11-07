#include "adapter/openai/chat.hpp"

#include <json.hpp>
#include <memory>

#include "adapter/openai/codec.hpp"
#include "adapter/wire.hpp"

using nlohmann::json;

namespace adapter::openai
{

namespace
{

class OpenAIChat final : public IChat
{
public:
    explicit OpenAIChat(const LLMConfig& cfg) : m_wire(cfg, WireInfo{})
    {
    }

    Result<ChatResponse> chat(const ChatRequest& req) override
    {
        if (req.messages == nullptr)
            return make_error<ChatResponse>(Err::BadResponse, "messages 不能为空");

        // 1. 组装标准请求体:{model, messages, stream, tools?, temperature?}
        json body = {
            {"model", m_wire.cfg().model},
            {"messages", encode_messages(*req.messages)},
            {"stream", false},  // 非流式，一次性返回
        };
        if (req.tools != nullptr && !req.tools->empty())
            body["tools"] = encode_tools(*req.tools);  // 不传工具时干脆不要这个字段
        if (req.temperature >= 0.0f)
            body["temperature"] = static_cast<double>(req.temperature);  // json 存 double，显式转免得 -Wdouble-promotion

        // 2. 发请求 + 3. 解析响应
        auto res = m_wire.post_json(m_wire.info().chat_suffix, body);
        if (!res)
            return make_error<ChatResponse>(res.err, res.detail);

        return decode_chat_response(res.value);
    }

private:
    Wire m_wire;
};

}  // namespace

std::shared_ptr<IChat> make_chat(const LLMConfig& cfg)
{
    return std::make_shared<OpenAIChat>(cfg);
}

}  // namespace adapter::openai
