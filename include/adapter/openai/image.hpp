#pragma once

#include <memory>

#include "adapter/capability.hpp"
#include "config.hpp"

namespace adapter::openai
{

// 造一个文生图客户端(/images/generations)。
// 统一要 b64_json 返回，省掉"先拿 URL 再下载"那一步 —— 传输层目前只有 POST
std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg);

}  // namespace adapter::openai
