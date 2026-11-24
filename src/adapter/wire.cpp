#include "adapter/wire.hpp"

#include <optional>
#include <utility>

#include "common/http_client.hpp"
#include "common/json_util.hpp"
#include "common/log.hpp"
#include "common/str_util.hpp"
#include "common/text.hpp"

using nlohmann::json;

namespace adapter
{

namespace
{

// 按点号路径取一个值："error.message" -> resp["error"]["message"]
// 取不到返回 nullopt，中间任何一层不是对象也返回 nullopt
std::optional<json> probe(const json& j, const std::string& path)
{
    if (path.empty() || !j.is_object())
        return std::nullopt;

    const json* cur = &j;
    std::size_t begin = 0;
    while (true)
    {
        const std::size_t dot = path.find('.', begin);
        const std::string key =
            path.substr(begin, dot == std::string::npos ? std::string::npos : dot - begin);

        if (!cur->is_object())
            return std::nullopt;
        auto it = cur->find(key);
        if (it == cur->end())
            return std::nullopt;

        cur = &(*it);
        if (dot == std::string::npos)
            break;
        begin = dot + 1;
    }
    return *cur;
}

// HTTP 状态码 -> 错误分类。分类决定调用方能不能重试
Err classify(long status)
{
    if (status == 401 || status == 403)
        return Err::Auth;
    if (status == 429)
        return Err::RateLimit;
    if (status >= 500)
        return Err::Server;
    return Err::BadResponse;
}

// 下载图片的字节上限。1024x1024 的 png 一般 1-3MB，4096 级别的也到不了这个数。
// 有上限才能防住"服务端给了个坏地址，回来一堆垃圾把内存吃光"
constexpr std::size_t kMaxDownloadBytes = 32 * 1024 * 1024;

// 有些 CDN 对没有 UA 的请求直接 403
constexpr const char* kDownloadUserAgent = "spriteAgent/1.0";

}  // namespace

Wire::Wire(LLMConfig cfg, WireInfo info) : m_cfg(std::move(cfg)), m_info(std::move(info))
{
}

Result<http::Request>
Wire::build_request(const std::string& suffix, const json& body, long read_timeout_sec) const
{
    // 0. 并入配置里的可选字段。重名直接报错 —— 静默覆盖会让"配了却没生效"极难查
    json merged;
    const json* payload = &body;
    if (!m_cfg.extra_body.is_null() && !m_cfg.extra_body.empty())
    {
        if (!m_cfg.extra_body.is_object())
        {
            return make_error<http::Request>(Err::Unsupported,
                                             "config 里 extra_body 必须是 JSON 对象");
        }

        merged = body;
        for (const auto& item : m_cfg.extra_body.items())
        {
            if (merged.contains(item.key()))
            {
                return make_error<http::Request>(Err::Unsupported,
                                                 "config 里 extra_body 的 " + item.key()
                                                     + " 与请求体自带字段重名,请改名或删掉");
            }
            merged[item.key()] = item.value();
        }
        payload = &merged;
    }

    // 1. 组装请求
    http::Request hreq;
    hreq.url = str::rstrip(m_cfg.base_url, '/') + suffix;
    hreq.headers = {
        {m_info.auth_header, m_info.auth_prefix + m_cfg.api_key},
        {"Content-Type", "application/json"},
    };
    for (const auto& h : m_info.extra_headers)
        hreq.headers.push_back(h);
    // error_handler_t::replace：非法 UTF-8 换成 U+FFFD 而不是抛异常。
    // 请求体里任何一处编码不合法都不该让进程 abort(输入/文件内容都可能是 GBK)
    hreq.body = json_util::dump_safe(*payload);
    hreq.read_timeout_sec = read_timeout_sec;
    return make_value(std::move(hreq));
}

Result<json> Wire::post_json(const std::string& suffix, const json& body) const
{
    auto built = build_request(suffix, body, m_info.read_timeout_sec);
    if (!built)
        return make_error<json>(built.err, built.detail);

    // 2. 发请求
    const http::Request& hreq = built.value;
    const http::Response hres = http::post(hreq);

    if (!hres.ok)
    {
        logging::error("[请求失败] " + hres.error + " (curl=" + std::to_string(hres.curl_code)
                       + ") 耗时=" + std::to_string(hres.cost_ms) + "ms"
                       + " 首字节=" + std::to_string(hres.first_byte_ms) + "ms"
                       + " 已收=" + std::to_string(hres.body.size()) + "B" + " 读超时="
                       + std::to_string(m_info.read_timeout_sec * 1000) + "ms" + " 请求体="
                       + std::to_string(hreq.body.size()) + "B" + " 模型=" + m_cfg.model);
        return make_error<json>(Err::Transport, hres.error);
    }

    if (hres.status != 200)
    {
        logging::error(
            "[HTTP " + std::to_string(hres.status) + "] 耗时=" + std::to_string(hres.cost_ms)
            + "ms 首字节=" + std::to_string(hres.first_byte_ms) + "ms 已收="
            + std::to_string(hres.body.size()) + "B 请求体=" + std::to_string(hreq.body.size())
            + "B 模型=" + m_cfg.model + " " + hres.body);
        return make_error<json>(classify(hres.status),
                                text::clip_mark(hres.body, 2000, "...(已截断)"));
    }

    // 3. 解析响应体
    json resp = json::parse(hres.body, nullptr, false);
    if (resp.is_discarded() || !resp.is_object())
    {
        logging::error("[JSON 解析失败] " + hres.body);
        return make_error<json>(Err::BadResponse, text::clip_mark(hres.body, 2000, "...(已截断)"));
    }

    // 200 里带 error 体的情况不少见(有些网关这么干)，探一下
    if (auto err_field = probe(resp, m_info.error_path))
    {
        logging::error("[接口返回错误] " + err_field->dump());
        return make_error<json>(Err::BadResponse,
                                err_field->is_string() ? err_field->get<std::string>()
                                                       : err_field->dump());
    }

    return make_value(std::move(resp));
}

Result<bool> Wire::post_stream(const std::string& suffix,
                               const json& body,
                               const std::function<void(std::string_view)>& on_chunk) const
{
    auto built = build_request(suffix, body, m_info.stream_read_timeout_sec);
    if (!built)
        return make_error<bool>(built.err, built.detail);

    http::Request hreq = std::move(built.value);
    hreq.on_chunk = on_chunk;
    // 流式响应本来就是长文本,不设体积上限。内存不会跟着涨:
    // 传输层在流式模式下只留前 4KB 用于错误诊断
    hreq.max_bytes = 0;

    const http::Response hres = http::post(hreq);

    if (!hres.ok)
    {
        logging::error("[流式请求失败] " + hres.error + " (curl=" + std::to_string(hres.curl_code)
                       + ") 耗时=" + std::to_string(hres.cost_ms) + "ms"
                       + " 首字节=" + std::to_string(hres.first_byte_ms) + "ms"
                       + " 已收=" + std::to_string(hres.body.size()) + "B" + " 读超时="
                       + std::to_string(m_info.stream_read_timeout_sec * 1000) + "ms" + " 请求体="
                       + std::to_string(hreq.body.size()) + "B" + " 模型=" + m_cfg.model);
        return make_error<bool>(Err::Transport, hres.error);
    }

    // 错误响应不是 SSE,是普通 JSON 或 HTML 错误页。传输层留的前 4KB 就是它,按普通请求报错
    if (hres.status != 200)
    {
        logging::error(
            "[HTTP " + std::to_string(hres.status) + "] 耗时=" + std::to_string(hres.cost_ms)
            + "ms 首字节=" + std::to_string(hres.first_byte_ms) + "ms 已收="
            + std::to_string(hres.body.size()) + "B 请求体=" + std::to_string(hreq.body.size())
            + "B 模型=" + m_cfg.model + " " + hres.body);
        return make_error<bool>(classify(hres.status),
                                text::clip_mark(hres.body, 2000, "...(已截断)"));
    }

    return make_value(true);
}

Result<std::string> Wire::get_bytes(const std::string& url) const
{
    if (url.empty())
        return make_error<std::string>(Err::BadResponse, "图片地址为空");

    http::Request hreq;
    hreq.url = url;
    // 只带 UA。绝对不能带 Authorization —— 这个地址大概率在第三方域名上，
    // 而 curl 跟随 302 时会把自定义头原样转发给新主机
    hreq.headers = {{"User-Agent", kDownloadUserAgent}};
    hreq.read_timeout_sec = m_info.read_timeout_sec;
    hreq.max_bytes = kMaxDownloadBytes;

    http::Response hres = http::get(hreq);
    if (!hres.ok)
    {
        logging::error("[图片下载失败] " + hres.error + " (curl=" + std::to_string(hres.curl_code)
                       + ") 耗时=" + std::to_string(hres.cost_ms)
                       + "ms 已收=" + std::to_string(hres.body.size()) + "B 地址=" + hreq.url);
        return make_error<std::string>(Err::Transport, hres.error);
    }

    if (hres.status != 200)
    {
        logging::error("[图片下载 HTTP " + std::to_string(hres.status) + "] 地址=" + hreq.url);
        // 错误体多半是一大段 HTML，截断后再往上传
        return make_error<std::string>(classify(hres.status),
                                       text::clip_mark(hres.body, 500, "...(已截断)"));
    }

    if (hres.body.empty())
        return make_error<std::string>(Err::BadResponse, "下载到的内容为空");

    return make_value(std::move(hres.body));
}

}  // namespace adapter
