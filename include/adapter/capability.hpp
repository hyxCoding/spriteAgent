#pragma once

#include "adapter/llm_types.hpp"
#include "common/result.hpp"

// 模态能力接口。按模态切,不按协议切:
// 同一模态在不同协议下的差异由各协议实现吸收,同一协议下的不同模态共享传输和鉴权。
// 协议没有某个模态时工厂返回 nullptr,调用方拿 nullptr 就能提前提示"当前模型不支持"。
namespace adapter
{

class IChat
{
   public:
    virtual ~IChat() = default;

    // 多轮文本对话,messages 里只有纯文本
    virtual Result<ChatResponse> chat(const ChatRequest& req) = 0;

    // 单轮多模态:一次请求带一张图,只拿回文本,不碰上下文
    virtual Result<ChatResponse> vision(const VisionRequest& req) = 0;
};

class IImageGen
{
   public:
    virtual ~IImageGen() = default;

    virtual Result<ImageGenResponse> generate(const ImageGenRequest& req) = 0;
};

}  // namespace adapter
