#include <json.hpp>
#include <memory>
#include <utility>

#include "adapter/openai/factory.hpp"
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

        // 1. 组装标准请求体:{model, messages, tools?}
        json body = {
            {"model", m_wire.cfg().model},
            {"messages", encode_messages(*req.messages)},
        };
        if (req.tools != nullptr && !req.tools->empty())
            body["tools"] = encode_tools(*req.tools);  // 不传工具时干脆不要这个字段

        return send(std::move(body), req.on_reasoning);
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
        };

        return send(std::move(body), nullptr);  // 识图不显示思考过程
    }

   private:
    // 按 stream 配置发请求:关就走普通 JSON,开就走 SSE 增量解析。
    // body 里不用自己填 stream,这里统一加
    Result<ChatResponse> send(json body,
                              const std::function<void(const std::string&)>& on_reasoning)
    {
        body["stream"] = m_wire.cfg().stream;

        if (!m_wire.cfg().stream)
        {
            auto res = m_wire.post_json(m_wire.info().chat_suffix, body);
            if (!res)
                return make_error<ChatResponse>(res.err, res.detail);
            return decode_chat_response(res.value);
        }

        // 不带这个字段服务端不会在流末尾补 usage,压缩判断只能退回按字符数粗估
        body["stream_options"] = {{"include_usage", true}};

        StreamDecoder decoder(on_reasoning);
        auto res = m_wire.post_stream(m_wire.info().chat_suffix,
                                      body,
                                      [&decoder](std::string_view raw) { decoder.feed(raw); });
        if (!res)
            return make_error<ChatResponse>(res.err, res.detail);

        // 坏帧会在这里带着原因报错
        return decoder.finish();
    }

    Wire m_wire;
};

}  // namespace

std::shared_ptr<IChat> make_chat(const LLMConfig& cfg)
{
    return std::make_shared<OpenAIChat>(cfg);
}

}  // namespace adapter::openai
