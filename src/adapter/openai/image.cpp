#include "adapter/openai/image.hpp"

#include <json.hpp>
#include <memory>
#include <utility>

#include "adapter/mime.hpp"
#include "adapter/wire.hpp"
#include "codec.hpp"
#include "str_util.hpp"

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

        // 解析方式由配置显式决定,配置写错就在这里明确失败
        const std::string kind = str::lower(m_wire.cfg().image_gen_return_kind);
        if (kind != "base64" && kind != "url")
        {
            return make_error<ImageGenResponse>(
                Err::Unsupported, "image_gen_return_kind 只能是 base64 或 url，当前: " + kind);
        }

        const bool want_url = (kind == "url");
        const std::string field = want_url ? "url" : "b64_json";

        json body = {
            {"model", m_wire.cfg().model},
            {"prompt", req.prompt},
            {"response_format", field},
            {"output_format", "png"},
        };

        if (!req.size.empty())
            body["size"] = req.size;
        if (!req.background.empty())
            body["background"] = req.background;

        // 图生图:输入图转成 data URL 塞进 image 字段。单图发字符串、多图发数组 ——
        // 这是兼容层最常见的形状。官方 OpenAI 的图生图走 multipart /images/edits,
        // 不在这个端点上,所以那种实现当前不支持
        if (!req.images.empty())
        {
            if (req.images.size() == 1)
            {
                body["image"] =
                    make_data_url(req.images.front().mime, base64_encode(req.images.front().data));
            }
            else
            {
                json images = json::array();
                for (const auto& img : req.images)
                    images.push_back(make_data_url(img.mime, base64_encode(img.data)));
                body["image"] = std::move(images);
            }
        }

        auto res = m_wire.post_json(m_wire.info().image_suffix, body);
        if (!res)
            return make_error<ImageGenResponse>(res.err, res.detail);

        const json& resp = res.value;
        if (!resp.contains("data") || !resp["data"].is_array() || resp["data"].empty())
            return make_error<ImageGenResponse>(Err::BadResponse, "响应缺少 data 数组");

        ImageGenResponse out;
        for (const auto& item : resp["data"])
        {
            // 只要配置指定的那个字段，另一个出现了也不认 —— 这正是"不做兜底"的含义
            if (!item.is_object() || !item.contains(field) || !item[field].is_string())
                continue;

            std::string payload = item[field].get<std::string>();
            if (payload.empty())
                continue;

            if (want_url)
            {
                // 下载在这一层做掉，上层永远只看到图片字节，不用关心协议差异。
                // 下载失败直接算整体失败：只返回一半结果，调用方还得自己判断哪个能用
                auto data = m_wire.get_bytes(payload);
                if (!data)
                    return make_error<ImageGenResponse>(data.err, "图片下载失败: " + data.detail);
                out.images.push_back(std::move(data.value));
                continue;
            }

            // base64 也在这里解掉:上层只该拿到能直接落盘的字节
            auto decoded = base64_decode(payload);
            if (!decoded)
            {
                return make_error<ImageGenResponse>(Err::BadResponse,
                                                    "响应里的 base64 图片无法解码");
            }
            out.images.push_back(std::move(*decoded));
        }

        if (out.images.empty())
        {
            return make_error<ImageGenResponse>(
                Err::BadResponse,
                std::string("响应 data 里没有 ") + field
                    + " 字段，核对 image_gen_return_kind 是否与服务端一致");
        }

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
