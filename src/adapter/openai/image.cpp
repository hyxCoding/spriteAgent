#include "adapter/openai/image.hpp"

#include <json.hpp>
#include <memory>
#include <utility>

#include "adapter/wire.hpp"
#include "codec.hpp"

using nlohmann::json;

namespace adapter::openai
{

namespace
{

class OpenAIImageGen final : public IImageGen
{
public:
    explicit OpenAIImageGen(const LLMConfig& cfg) : m_wire(cfg, WireInfo{})
    {
    }

    Result<ImageGenResponse> generate(const ImageGenRequest& req) override
    {
        if (req.prompt.empty())
            return make_error<ImageGenResponse>(Err::BadResponse, "prompt 不能为空");

        // 统一要 base64 返回。dall-e-3 默认给 URL，那条路要 http::get 去下载，
        // 传输层现在只有 POST，所以这里强制 b64_json
        json body = {
            {"model", m_wire.cfg().model},
            {"prompt", req.prompt},
            {"n", req.n},
            {"response_format", "b64_json"},
        };
        if (!req.size.empty())
            body["size"] = req.size;
        if (!req.background.empty())
            body["background"] = req.background;
        if (!req.output_format.empty())
            body["output_format"] = req.output_format;

        auto res = m_wire.post_json(m_wire.info().image_suffix, body);
        if (!res)
            return make_error<ImageGenResponse>(res.err, res.detail);

        const json& resp = res.value;
        if (!resp.contains("data") || !resp["data"].is_array() || resp["data"].empty())
            return make_error<ImageGenResponse>(Err::BadResponse, "响应缺少 data 数组");

        const std::string mime =
            req.output_format.empty() ? "image/png" : "image/" + req.output_format;

        ImageGenResponse out;
        for (const auto& item : resp["data"])
        {
            if (!item.is_object())
                continue;

            // 有的实现即使要了 b64_json 也塞了 url，两个都认，优先内联
            if (item.contains("b64_json") && item["b64_json"].is_string())
            {
                ImageBlob blob;
                blob.kind = ImageBlob::Kind::Base64;
                blob.data = item["b64_json"].get<std::string>();
                blob.mime = mime;
                if (!blob.data.empty())
                    out.images.push_back(std::move(blob));
            }
            else if (item.contains("url") && item["url"].is_string())
            {
                // 上层拿到 Url 需要自己下载；现在没有 GET 能力，只能提示
                ImageBlob blob;
                blob.kind = ImageBlob::Kind::Url;
                blob.data = item["url"].get<std::string>();
                blob.mime = mime;
                if (!blob.data.empty())
                    out.images.push_back(std::move(blob));
            }
        }

        if (out.images.empty())
            return make_error<ImageGenResponse>(Err::BadResponse, "data 里没有可用图片");

        out.usage = decode_usage(resp);
        Result<ImageGenResponse> res_out;
        res_out.value = std::move(out);
        return res_out;
    }

private:
    Wire m_wire;
};

}  // namespace

std::shared_ptr<IImageGen> make_image_gen(const LLMConfig& cfg)
{
    return std::make_shared<OpenAIImageGen>(cfg);
}

}  // namespace adapter::openai
