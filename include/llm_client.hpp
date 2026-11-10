#pragma once

#include "adapter/adapter.hpp"
#include "config.hpp"

struct LLMClient
{
    LLMClient() = default;

    bool needCompaction = false;

    LLMConfig config;

    // 跑一轮对话。协议差异全在 adapter 里，这里只管配置和压缩判断。
    adapter::Result<adapter::ChatResponse> chat(const adapter::ChatRequest& req);

    // 单轮看图，用完即弃：不写上下文、不影响压缩判断。
    adapter::Result<adapter::ChatResponse> vision(const adapter::VisionRequest& req);

    // 单轮文生图，同样不碰上下文。返回的是图片数据本身，落盘由调用方负责。
    adapter::Result<adapter::ImageGenResponse> image_gen(const adapter::ImageGenRequest& req);
};
