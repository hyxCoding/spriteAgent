#pragma once

#include <memory>

#include "adapter/capability.hpp"
#include "config.hpp"

// 按 (协议, 模态) 造客户端。协议不支持该模态时返回 nullptr。
namespace adapter
{

// protocol 目前由调用方显式传，因为 LLMConfig 还没有 protocol 字段。
// 等 config.hpp 加上该字段后，这里改成从 cfg 里读，其余代码不用动
std::shared_ptr<IChat> make_chat(const LLMConfig& cfg, Protocol protocol = Protocol::OpenAI);

std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg,
                                          Protocol protocol = Protocol::OpenAI);

}  // namespace adapter
