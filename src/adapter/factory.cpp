#include "adapter/factory.hpp"

#include "adapter/openai/chat.hpp"
#include "adapter/openai/image.hpp"

namespace adapter
{

std::shared_ptr<IChat> make_chat(const LLMConfig& cfg, Protocol protocol)
{
    switch (protocol)
    {
    case Protocol::OpenAI:
        return openai::make_chat(cfg);

    // Anthropic 要单独写一份 messages 编解码：system 提到顶层、content 必须是数组；
    // Gemini 是 parts / functionCall，role 还叫 model。都还没做
    case Protocol::Anthropic:
    case Protocol::Gemini:
        break;
    }
    return nullptr;  // 调用方拿 nullptr 给"当前协议不支持该模态"的明确提示
}

std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg, Protocol protocol)
{
    switch (protocol)
    {
    case Protocol::OpenAI:
        return openai::make_image_gen(cfg);

    // Anthropic 没有文生图接口；Gemini 的 imagen 走 predict，要另写
    case Protocol::Anthropic:
    case Protocol::Gemini:
        break;
    }
    return nullptr;
}

}  // namespace adapter
