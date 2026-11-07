#include "adapter/wire.hpp"

#include <iostream>
#include <json.hpp>
#include <optional>
#include <utility>

#include "encoding.hpp"
#include "http_client.hpp"

using nlohmann::json;

namespace adapter
{

namespace
{

// 去掉尾部斜杠，免得拼出 //chat/completions
std::string trim_slash(std::string s)
{
    while (!s.empty() && s.back() == '/')
        s.pop_back();
    return s;
}

// 错误体可能是一大段 HTML(网关报错)，全塞进 detail 会把日志和模型上下文都撑爆。
// 必须按 UTF-8 字符边界截断:detail 会原样回到调用方、再进模型上下文，
// 按字节 substr 会把中文/emoji 切成半个，留下非法 UTF-8
std::string clip(const std::string& s, std::size_t n)
{
    if (s.size() <= n)
        return s;
    return encoding::clip_utf8(s, n) + "...(已截断)";
}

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

}  // namespace

Wire::Wire(LLMConfig cfg, WireInfo info) : m_cfg(std::move(cfg)), m_info(std::move(info))
{
}

Result<json> Wire::post_json(const std::string& suffix, const json& body) const
{
    // 1. 组装请求
    http::Request hreq;
    hreq.url = trim_slash(m_cfg.base_url) + suffix;
    hreq.headers = {
        {m_info.auth_header, m_info.auth_prefix + m_cfg.api_key},
        {"Content-Type", "application/json"},
    };
    for (const auto& h : m_info.extra_headers)
        hreq.headers.push_back(h);
    // error_handler_t::replace：非法 UTF-8 换成 U+FFFD 而不是抛异常。
    // 请求体里任何一处编码不合法都不该让进程 abort(输入/文件内容都可能是 GBK)
    hreq.body = body.dump(-1, ' ', false, json::error_handler_t::replace);
    hreq.read_timeout_sec = m_info.read_timeout_sec;

    // 2. 发请求
    const http::Response hres = http::post(hreq);

    if (!hres.ok)
    {
        std::cerr << "[请求失败] " << hres.error << " (curl=" << hres.curl_code
                  << ") 耗时=" << hres.cost_ms << "ms"
                  << " 首字节=" << hres.first_byte_ms << "ms"
                  << " 已收=" << hres.body.size() << "B"
                  << " 读超时=" << m_info.read_timeout_sec * 1000 << "ms"
                  << " 请求体=" << hreq.body.size() << "B"
                  << " 模型=" << m_cfg.model << "\n";
        return make_error<json>(Err::Transport, hres.error);
    }

    if (hres.status != 200)
    {
        std::cerr << "[HTTP " << hres.status << "] 耗时=" << hres.cost_ms
                  << "ms 首字节=" << hres.first_byte_ms << "ms 已收=" << hres.body.size()
                  << "B 请求体=" << hreq.body.size() << "B 模型=" << m_cfg.model << " "
                  << hres.body << "\n";
        return make_error<json>(classify(hres.status), clip(hres.body, 2000));
    }

    // 3. 解析响应体
    json resp = json::parse(hres.body, nullptr, false);
    if (resp.is_discarded() || !resp.is_object())
    {
        std::cerr << "[JSON 解析失败] " << hres.body << "\n";
        return make_error<json>(Err::BadResponse, clip(hres.body, 2000));
    }

    // 200 里带 error 体的情况不少见(有些网关这么干)，探一下
    if (auto err_field = probe(resp, m_info.error_path))
    {
        std::cerr << "[接口返回错误] " << err_field->dump() << "\n";
        return make_error<json>(Err::BadResponse,
                                err_field->is_string() ? err_field->get<std::string>()
                                                       : err_field->dump());
    }

    Result<json> out;
    out.value = std::move(resp);
    return out;
}

}  // namespace adapter
