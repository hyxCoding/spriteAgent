#include "adapter/openai/chat.hpp"

#include <json.hpp>
#include <memory>

#include "adapter/wire.hpp"
#include "codec.hpp"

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

        // 1. 组装标准请求体:{model, messages, stream, tools?, temperature?, max_tokens?}
        json body = {
            {"model", m_wire.cfg().model},
            {"messages", encode_messages(*req.messages)},
            // 固定 false：http 层是攒完整 body 才返回的，发 stream:true 会拿到 SSE 文本、
            // json 解析必失败。config.stream 先留着，等传输层支持分块再启用
            {"stream", m_wire.cfg().stream},
        };
        if (req.tools != nullptr && !req.tools->empty())
            body["tools"] = encode_tools(*req.tools);  // 不传工具时干脆不要这个字段

        // 请求级覆盖优先，没填就用配置里的默认值；两边都没有就不发这个字段
        const auto temperature = req.temperature ? req.temperature : m_wire.cfg().temperature;
        if (temperature)
            body["temperature"] = static_cast<double>(*temperature);  // json 存 double

        const auto max_tokens = req.max_tokens ? req.max_tokens : m_wire.cfg().max_tokens;
        if (max_tokens)
            body["max_tokens"] = *max_tokens;

        // 2. 发请求 + 3. 解析响应
        auto res = m_wire.post_json(m_wire.info().chat_suffix, body);
        if (!res)
            return make_error<ChatResponse>(res.err, res.detail);

        return decode_chat_response(res.value);
    }

    // 单轮多模态：一条 user 消息，content 是 [文字, 图片] 的 part 数组。
    // 跟 chat 共用同一个端点、同一套鉴权和错误处理，只是 messages 里那一条不同
    Result<ChatResponse> vision(const VisionRequest& req) override
    {
        if (req.image_url.empty())
            return make_error<ChatResponse>(Err::BadResponse, "image_url 不能为空");

        json body = {
            {"model", m_wire.cfg().model},
            {"messages",
             json::array({encode_vision_message(req.prompt, req.image_url, req.detail)})},
            {"stream", m_wire.cfg().stream},
        };

        const auto temperature = req.temperature ? req.temperature : m_wire.cfg().temperature;
        if (temperature)
            body["temperature"] = static_cast<double>(*temperature);

        const auto max_tokens = req.max_tokens ? req.max_tokens : m_wire.cfg().max_tokens;
        if (max_tokens)
            body["max_tokens"] = *max_tokens;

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
