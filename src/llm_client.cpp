#include "llm_client.hpp"

#include <cstddef>

#include "adapter/factory.hpp"

Result<adapter::ChatResponse> LLMClient::chat(const adapter::ChatRequest& req)
{
    // 客户端本身无状态，每次现造一个，省掉缓存和生命周期管理。
    // 相比一次 HTTP 往返，多一次小对象分配可以忽略
    auto client = adapter::make_chat(config);
    if (!client)
    {
        return make_error<adapter::ChatResponse>(Err::Unsupported,
                                                 "不支持的协议: " + config.protocol);
    }

    auto res = client->chat(req);
    if (!res)
        return res;

    return res;
}

Result<adapter::ChatResponse> LLMClient::vision(const adapter::VisionRequest& req)
{
    auto client = adapter::make_chat(config);
    if (!client)
    {
        return make_error<adapter::ChatResponse>(Err::Unsupported,
                                                 "不支持的协议: " + config.protocol);
    }

    // 单轮调用，不读 usage 也不置 needCompaction：图片不进上下文，
    // 这次的 token 消耗跟历史体积无关
    return client->vision(req);
}

Result<adapter::ImageGenResponse> LLMClient::image_gen(const adapter::ImageGenRequest& req)
{
    // 和 vision 不同，这里要的是图片生成能力而不是对话能力：
    // 有的协议(比如 Anthropic)能聊天但没有文生图接口，工厂会返回 nullptr
    auto client = adapter::make_image_gen(config);
    if (!client)
    {
        return make_error<adapter::ImageGenResponse>(Err::Unsupported,
                                                     "当前协议不支持文生图: " + config.protocol);
    }

    // 返回形态由 config 决定，而适配器构造时就拿到了同一份配置，不用再传一遍
    return client->generate(req);
}
