#pragma once

#include "adapter/llm_types.hpp"
#include "common/result.hpp"
#include "llm_config.hpp"

struct LLMClient
{
    LLMClient() = default;

    bool needCompaction = false;

    LLMConfig config;

    // 多轮对话。协议差异在 adapter 里,这里只管配置和压缩判断
    Result<adapter::ChatResponse> chat(const adapter::ChatRequest& req);

    // 单轮看图,用完即弃:不写上下文、不影响压缩判断
    Result<adapter::ChatResponse> vision(const adapter::VisionRequest& req);

    // 单轮生图,同样不碰上下文。返回图片字节,落盘由调用方负责
    Result<adapter::ImageGenResponse> image_gen(const adapter::ImageGenRequest& req);
};
