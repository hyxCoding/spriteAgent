#pragma once

#include <memory>
#include <optional>
#include <string>

#include "adapter/capability.hpp"
#include "config.hpp"

// 按 (协议, 模态) 造客户端。协议不支持该模态时返回 nullptr。
namespace adapter
{

// 配置里的协议名("OpenAI" / "Anthropic" / "Gemini"，大小写不敏感)-> 枚举。
// 空串按 OpenAI 处理。
// 认不出来返回 nullopt，调用方据此给出"不支持的协议"提示
std::optional<Protocol> protocol_from_string(const std::string& name);

std::shared_ptr<IChat> make_chat(const LLMConfig& cfg);

std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg);

}  // namespace adapter
