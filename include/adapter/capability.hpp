#pragma once

#include "adapter/types.hpp"

// 模态能力接口。按模态切，不按协议切：
//   * 同一模态在不同协议下的差异全在请求体/响应体骨架里，由各协议实现吸收；
//   * 同一协议下的不同模态共享传输、鉴权、错误处理，走 wire.hpp。
// 一个协议没有某个模态时工厂返回 nullptr，而不是给一个只会报错的空实现 ——
// 调用方拿 nullptr 就能提前给出"当前模型不支持"的提示，不用等请求发出去再失败。
namespace adapter
{

class IChat
{
   public:
    virtual ~IChat() = default;

    // 多轮文本对话。messages 是上下文，里面只有纯文本
    virtual Result<ChatResponse> chat(const ChatRequest& req) = 0;

    // 单轮多模态：一次请求里带一张图，只拿回文本，不碰上下文。
    virtual Result<ChatResponse> vision(const VisionRequest& req) = 0;
};

class IImageGen
{
   public:
    virtual ~IImageGen() = default;
    virtual Result<ImageGenResponse> generate(const ImageGenRequest& req,
                                              adapter::ImageBlob::Kind kind) = 0;
};

}  // namespace adapter
