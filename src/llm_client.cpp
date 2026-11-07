#include "llm_client.hpp"

#include <iostream>
#include <json.hpp>

#include "http_client.hpp"

using nlohmann::json;

std::size_t calculate_tokens(std::size_t bytes)
{  // 粗算上下文token,兜底逻辑
    return static_cast<std::size_t>(bytes / 2.0);
}

std::optional<std::size_t> get_total_tokens(const nlohmann::json& resp)
{
    if (!resp.is_object())
        return std::nullopt;

    auto usage_it = resp.find("usage");
    if (usage_it == resp.end() || !usage_it->is_object())
        return std::nullopt;

    auto total_it = usage_it->find("total_tokens");
    if (total_it == usage_it->end())
        return std::nullopt;

    if (total_it->is_number_integer())
    {
        return total_it->get<std::size_t>();
    }
    // 兼容某些返回把数字写成浮点的情况（如 21.0）
    if (total_it->is_number_float())
    {
        return static_cast<std::size_t>(total_it->get<double>());
    }
    return std::nullopt;
}

std::optional<json> LLMClient::chat(const json& messages, const json& tools)
{
    // 1. 组装标准请求体:{model, messages, stream, tools?, temperature?, max_tokens?}
    json req = {
        {"model", config.model},
        {"messages", messages},
        {"stream", false},  // 非流式,一次性返回
    };
    if (!tools.empty())
    {
        req["tools"] = tools;  // 不传工具时干脆不要这个字段,别发空数组
    }
    // 没配置就不发,交给服务端默认
    if (config.temperature)
    {
        req["temperature"] = static_cast<double>(*config.temperature);  // json 存 double
    }
    if (config.max_tokens)
    {
        req["max_tokens"] = *config.max_tokens;
    }

    // 非流式下服务端生成完整段回复才发首字节,所以它等于「允许的最长空闲时间」
    constexpr long kReadTimeoutSec = 210;

    // 2. 发请求
    http::Request hreq;
    hreq.url = config.base_url + "/chat/completions";
    hreq.headers = {
        {"Authorization", "Bearer " + config.api_key},
        {"Content-Type", "application/json"},
    };
    // error_handler_t::replace:非法 UTF-8 换成 U+FFFD 而不是抛异常。
    // 请求体里任何一处编码不合法都不该让进程 abort(输入/文件内容都可能是 GBK)
    hreq.body = req.dump(-1, ' ', false, json::error_handler_t::replace);
    hreq.read_timeout_sec = kReadTimeoutSec;

    const http::Response hres = http::post(hreq);

    if (!hres.ok)
    {
        std::cerr << "[请求失败] " << hres.error << " (curl=" << hres.curl_code
                  << ") 耗时=" << hres.cost_ms << "ms"
                  << " 首字节=" << hres.first_byte_ms << "ms"
                  << " 已收=" << hres.body.size() << "B"
                  << " 读超时=" << kReadTimeoutSec * 1000 << "ms"
                  << " 请求体=" << hreq.body.size() << "B"
                  << " 模型=" << config.model << "\n";
        return std::nullopt;
    }
    if (hres.status != 200)
    {
        std::cerr << "[HTTP " << hres.status << "] 耗时=" << hres.cost_ms
                  << "ms 首字节=" << hres.first_byte_ms << "ms 已收=" << hres.body.size()
                  << "B 请求体=" << hreq.body.size() << "B 模型=" << config.model << " "
                  << hres.body << "\n";
        return std::nullopt;
    }

    // 3. 解析标准响应体:{"choices":[{"message":{...},"finish_reason":"..."}],...}
    auto resp = json::parse(hres.body, nullptr, false);
    if (resp.is_discarded() || !resp.is_object())
    {
        std::cerr << "[JSON 解析失败] " << hres.body << "\n";
        return std::nullopt;
    }
    // 标准错误体:{"error":{"message":"...","type":"..."}}
    if (resp.contains("error"))
    {
        std::cerr << "[接口返回错误] " << resp["error"].dump() << "\n";
        return std::nullopt;
    }
    if (!resp.contains("choices") || !resp["choices"].is_array() || resp["choices"].empty())
    {
        std::cerr << "[响应格式异常] " << hres.body << "\n";
        return std::nullopt;
    }

    const auto& choice = resp["choices"][0];
    if (!choice.is_object() || !choice.contains("message") || !choice["message"].is_object())
    {
        std::cerr << "[响应缺少 message] " << hres.body << "\n";
        return std::nullopt;
    }

    size_t token = 0;
    auto get_token = get_total_tokens(resp);
    if (get_token.has_value())
    {
        token = get_token.value();
    }
    else  // 兜底,粗略估算
    {
        token = calculate_tokens(hreq.body.size());
    }

    if (token > static_cast<std::size_t>(config.compaction_threshold * config.context_length))
    {
        needCompaction = true;
    }

    return choice["message"];
}
