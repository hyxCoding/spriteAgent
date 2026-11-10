#include "llm_client.hpp"

#include <cstddef>
#include <string>

#include "str_util.hpp"

namespace
{

// 服务端没给 usage 时的兜底：按消息文本字节数粗估。
// 中文一个字 3 字节、英文一个词约 4-5 字节，除 2 是个粗糙但方向对的近似，
// 只用来判断"该不该压缩"，不参与计费
std::size_t rough_tokens(const adapter::ChatRequest& req)
{
    if (req.messages == nullptr)
        return 0;

    std::size_t bytes = 0;
    for (const auto& m : *req.messages)
        bytes += m.text.size();
    return bytes / 2;
}

}  // namespace

adapter::Result<adapter::ChatResponse> LLMClient::chat(const adapter::ChatRequest& req)
{
    // 客户端本身无状态，每次现造一个，省掉缓存和生命周期管理。
    // 相比一次 HTTP 往返，多一次小对象分配可以忽略
    auto client = adapter::make_chat(config);
    if (!client)
    {
        return adapter::make_error<adapter::ChatResponse>(adapter::Err::Unsupported,
                                                          "不支持的协议: " + config.protocol);
    }

    auto res = client->chat(req);
    if (!res)
        return res;

    // 上下文快到上限时置位，下一轮开头 Agent 会压缩
    const std::size_t total = res.value.usage.valid ? res.value.usage.total : rough_tokens(req);
    if (total > static_cast<std::size_t>(config.compaction_threshold * config.context_length))
        needCompaction = true;

    return res;
}

adapter::Result<adapter::ChatResponse> LLMClient::vision(const adapter::VisionRequest& req)
{
    auto client = adapter::make_chat(config);
    if (!client)
    {
        return adapter::make_error<adapter::ChatResponse>(adapter::Err::Unsupported,
                                                          "不支持的协议: " + config.protocol);
    }

    // 单轮调用，不读 usage 也不置 needCompaction：图片不进上下文，
    // 这次的 token 消耗跟历史体积无关
    return client->vision(req);
}

adapter::Result<adapter::ImageGenResponse> LLMClient::image_gen(const adapter::ImageGenRequest& req)
{
    // 和 vision 不同，这里要的是图片生成能力而不是对话能力：
    // 有的协议(比如 Anthropic)能聊天但没有文生图接口，工厂会返回 nullptr
    auto client = adapter::make_image_gen(config);
    if (!client)
    {
        return adapter::make_error<adapter::ImageGenResponse>(
            adapter::Err::Unsupported, "当前协议不支持文生图: " + config.protocol);
    }

    adapter::ImageBlob::Kind kind = adapter::ImageBlob::Kind::Base64;

    if (str::lower(config.image_gen_return_kind) == "url")
    {
        kind = adapter::ImageBlob::Kind::Url;
    }
    else if (str::lower(config.image_gen_return_kind) == "bytes")
    {
        kind = adapter::ImageBlob::Kind::Bytes;
    }

    return client->generate(req, kind);
}
