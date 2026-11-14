#pragma once

#include <memory>

#include "adapter/capability.hpp"
#include "config.hpp"

// OpenAI 协议族的两类客户端。对外只有两个工厂函数,具体实现类留在 .cpp 里 ——
// 外部拿到的永远是 IChat / IImageGen,拿不到 OpenAIChat。
//
// 以前这是两个各只有一行声明的头(chat.hpp / image.hpp),合在一处省一次 include。
namespace adapter::openai
{

std::shared_ptr<IChat> make_chat(const LLMConfig& cfg);

// 造一个图片生成客户端(OpenAI /images/generations)。
// 文生图和图生图共用这个端点:带输入图时把 data URL 塞进 image 字段。
// 响应取 b64_json 还是 url 由 LLMConfig::image_gen_return_kind 决定
std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg);

}  // namespace adapter::openai
