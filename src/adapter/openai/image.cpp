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

        // 优先要 base64 内联，省掉一次下载往返。但有些模型/网关不理这个字段，
        // 照样返回 url（dall-e-3 的默认形态），所以下面两种都认，url 由适配层自己下载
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
                // 下载在这一层做掉，上层永远只看到图片字节，不用关心协议差异。
                // 下载失败直接算整体失败：只返回一半结果，调用方还得自己判断哪个能用
                const std::string url = item["url"].get<std::string>();
                if (url.empty())
                    continue;

                auto data = m_wire.get_bytes(url);
                if (!data)
                {
                    return make_error<ImageGenResponse>(data.err,
                                                        "图片下载失败: " + data.detail);
                }

                ImageBlob blob;
                blob.kind = ImageBlob::Kind::Bytes;
                blob.data = std::move(data.value);
                blob.mime = mime;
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
