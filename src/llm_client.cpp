#include "llm_client.hpp"

// httplib 默认会给 >=1024 字节的请求体自动加 "Expect: 100-continue",
// 然后先等最多 1 秒看服务端回不回 100,再发 body。不少网关/WAF 对这个头处理不当,
// 会直接把连接断掉。这里整条关掉:不做 100-continue 握手,请求体一次发完。
// 注意:全项目只有本文件 include httplib.h,不会造成 inline 函数的 ODR 冲突。
#define CPPHTTPLIB_EXPECT_100_THRESHOLD 0
#include <chrono>
#include <iostream>
#include <json.hpp>

#include "httplib.h"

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
    // 1. 组装标准请求体:{model, messages, stream, tools?}
    json req = {
        {"model", config.model},
        {"messages", messages},
        {"stream", false},  // 非流式,一次性返回
    };
    if (!tools.empty())
    {
        req["tools"] = tools;  // 不传工具时干脆不要这个字段,别发空数组
    }

    // 读超时:非流式下服务端生成完整段回复才发首字节,所以它等于「允许的最长生成时间」。
    // 日志里引用同一个常量,避免两处写死后对不上
    constexpr int kReadTimeoutSec = 210;

    httplib::SSLClient cli(config.host, config.port);
#ifdef SPRITEAGENT_CA_CERT_FILE
    cli.set_ca_cert_path(SPRITEAGENT_CA_CERT_FILE);
#endif
    cli.enable_server_certificate_verification(true);
    cli.set_write_timeout(20, 0);
    cli.set_connection_timeout(20, 0);  // 20s
    cli.set_read_timeout(kReadTimeoutSec, 0);

    httplib::Headers headers = {
        {"Authorization", "Bearer " + config.api_key},
        {"Content-Type", "application/json"},
    };

    // error_handler_t::replace:非法 UTF-8 换成 U+FFFD 而不是抛异常。
    // 请求体里任何一处编码不合法都不该让进程 abort(输入/文件内容都可能是 GBK)
    std::string req_stream = req.dump(-1, ' ', false, json::error_handler_t::replace);

    // 计时 + 收字节进度:用来定位「等到读超时」到底卡在哪一段
    //   首字节=-1          → 服务端一个字节都没发过来
    //   首字节很小、已收<长度 → 收到了开头,然后停发/被截断
    //   已收=完整长度       → 字节都到了,卡在收尾
    const auto t0 = std::chrono::steady_clock::now();
    long long first_byte_ms = -1;
    std::string resp_body;
    resp_body.reserve(64 * 1024);

    auto res = cli.Post(config.path,
                        headers,
                        req_stream,
                        "application/json",
                        [&](const char* data, size_t len)
                        {
                            if (first_byte_ms < 0)
                            {
                                first_byte_ms =
                                    std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now() - t0)
                                        .count();
                            }
                            resp_body.append(data, len);
                            return true;
                        });
    const auto cost_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();

    // 2. HTTP 层
    if (!res)
    {
        std::cerr << "[请求失败] " << httplib::to_string(res.error()) << " 耗时=" << cost_ms << "ms"
                  << " 首字节=" << first_byte_ms << "ms"
                  << " 已收=" << resp_body.size() << "B"
                  << " 读超时=" << kReadTimeoutSec * 1000 << "ms"
                  << " 请求体=" << req_stream.size() << "B"
                  << " 模型=" << config.model << "\n";
        return std::nullopt;
    }
    if (res->status != 200)
    {
        std::cerr << "[HTTP " << res->status << "] 耗时=" << cost_ms
                  << "ms 首字节=" << first_byte_ms << "ms 已收=" << resp_body.size()
                  << "B 请求体=" << req_stream.size() << "B 模型=" << config.model << " "
                  << resp_body << "\n";
        return std::nullopt;
    }

    // 3. 解析标准响应体:{"choices":[{"message":{...},"finish_reason":"..."}],...}
    //    注意:用了 ContentReceiver 之后 res->body 是空的,一律读自己攒的 resp_body
    auto resp = json::parse(resp_body, nullptr, false);
    if (resp.is_discarded() || !resp.is_object())
    {
        std::cerr << "[JSON 解析失败] " << resp_body << "\n";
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
        std::cerr << "[响应格式异常] " << resp_body << "\n";
        return std::nullopt;
    }

    const auto& choice = resp["choices"][0];
    if (!choice.is_object() || !choice.contains("message") || !choice["message"].is_object())
    {
        std::cerr << "[响应缺少 message] " << resp_body << "\n";
        return std::nullopt;
    }

    size_t token;
    auto get_token = get_total_tokens(resp);
    if (get_token.has_value())
    {
        token = get_token.value();
    }

    else  // 兜底，粗略估算
    {
        token = calculate_tokens(req_stream.size());
    }

    if (token > static_cast<std::size_t>(compaction_threshold * context_length))
    {
        needCompaction = true;
    }

    return choice["message"];
}
