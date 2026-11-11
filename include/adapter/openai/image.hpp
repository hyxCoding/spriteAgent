#pragma once

#include <memory>

#include "adapter/capability.hpp"
#include "config.hpp"

namespace adapter::openai
{

// 造一个图片生成客户端(OpenAI /images/generations)。
// 文生图和图生图共用这个端点:带输入图时把 data URL 塞进 image 字段。
// 响应取 b64_json 还是 url 由 LLMConfig::image_gen_return_kind 决定
std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg);

}  // namespace adapter::openai
