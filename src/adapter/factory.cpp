#include "adapter/factory.hpp"

#include <cctype>
#include <string>

#include "adapter/openai/chat.hpp"
#include "adapter/openai/image.hpp"

namespace adapter
{

namespace
{

// 配置里手写的协议名大小写不统一，统一转小写再比
std::string to_lower(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

std::optional<Protocol> protocol_from_string(const std::string& name)
{
    if (name.empty())
        return Protocol::OpenAI;  // 老配置文件没这个字段，按默认协议走

    const std::string lower = to_lower(name);
    if (lower == "openai")
        return Protocol::OpenAI;
    if (lower == "anthropic")
        return Protocol::Anthropic;
    if (lower == "gemini")
        return Protocol::Gemini;
    return std::nullopt;
}

std::shared_ptr<IChat> make_chat(const LLMConfig& cfg)
{
    const auto protocol = protocol_from_string(cfg.protocol);
    if (!protocol)
        return nullptr;

    switch (*protocol)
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

std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg)
{
    const auto protocol = protocol_from_string(cfg.protocol);
    if (!protocol)
        return nullptr;

    switch (*protocol)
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
