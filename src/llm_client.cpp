#include "llm_client.hpp"

// 全项目只有本文件 include curl/curl.h。
// include 顺序有讲究:Windows 下 curl.h 会引入 winsock2.h,而 winsock2.h 必须
// 排在老版 windows.h 之前 —— 下面的 windows.h / wincrypt.h 正好排在 curl.h
// 之后,顺序是对的,不要调换。
#include <curl/curl.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>

#ifdef _WIN32
// curl.h 已经把 winsock2.h 引进来了。这里定义 WIN32_LEAN_AND_MEAN,让 windows.h
// 不要再带一份老版 winsock.h,否则两套 winsock 定义会打架。
// NOMINMAX 也必须有:windows.h 默认把 min/max 定义成宏,后面 include 的
// json.hpp / <algorithm> 里 std::min(a, b) 会被宏展开成语法错误。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincrypt.h>
#endif

#include <chrono>
#include <iostream>
#include <json.hpp>
#include <memory>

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

namespace
{
// curl 写回调的上下文:回调里需要「起始时刻、首字节时刻、body」三样东西
struct RecvCtx
{
    std::chrono::steady_clock::time_point t0;
    long long* first_byte_ms;
    std::string* body;
};

// 每收到一段数据就记下首字节时刻,并追加到 body。
// 返回值必须是「实际消费的字节数」:返回小于 size*nmemb 会让 curl 判定写失败
// (CURLE_WRITE_ERROR)并中止传输,所以这里永远返回 bytes。
size_t on_recv(char* ptr, size_t size, size_t nmemb, void* userdata)
{
    auto* ctx = static_cast<RecvCtx*>(userdata);
    const size_t bytes = size * nmemb;
    if (*ctx->first_byte_ms < 0)
    {
        *ctx->first_byte_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - ctx->t0)
                                  .count();
    }
    ctx->body->append(ptr, bytes);
    return bytes;
}

#ifdef _WIN32
// curl 用 OpenSSL 后端时**不读** Windows 系统证书存储:它只认 CURLOPT_CAINFO 指向的
// bundle 文件,而本项目的 openssl 包里只有 bin/lib/include,没有 cacert.pem。
// httplib 在 Windows 上是自动把 ROOT store 灌进 X509_STORE 的,所以换 curl 之后
// 必须自己补这一步 —— 否则握手时找不到任何可信根,所有 HTTPS 请求都会是
// curl=60 (CURLE_PEER_FAILED_VERIFICATION),首字节 -1、已收 0B。
//
// CURLOPT_SSL_CTX_FUNCTION 的回调时机正好:curl 建好 SSL_CTX、握手之前,
// 把系统 ROOT 里的证书逐张 d2i 成 X509 再塞进 store,效果和浏览器一致。
CURLcode load_windows_ca(CURL* /*curl*/, void* ssl_ctx, void* /*userptr*/)
{
    auto* ctx = static_cast<SSL_CTX*>(ssl_ctx);
    X509_STORE* store = SSL_CTX_get_cert_store(ctx);
    if (store == nullptr)
        return CURLE_SSL_CACERT_BADFILE;

    HCERTSTORE hstore = CertOpenSystemStoreA(0, "ROOT");
    if (hstore == nullptr)
        return CURLE_SSL_CACERT_BADFILE;

    // CertEnumCertificatesInStore 每次传入上一张,内部会释放上一张,传 nullptr 结束
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(hstore, cert)) != nullptr)
    {
        const auto* der = cert->pbCertEncoded;
        X509* x509 = d2i_X509(nullptr, &der, static_cast<long>(cert->cbCertEncoded));
        if (x509 != nullptr)
        {
            // 证书已经在 store 里时 X509_STORE_add_cert 返回 0。这不是错误,
            // 但会往 OpenSSL 错误队列里塞一条,顺手清掉免得后面误判
            X509_STORE_add_cert(store, x509);
            ERR_clear_error();
            X509_free(x509);
        }
    }
    CertCloseStore(hstore, 0);
    return CURLE_OK;
}
#endif
}  // namespace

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

    // 「读超时」:非流式下服务端生成完整段回复才发首字节,所以它等于「允许的最长
    // 空闲时间」。日志里引用同一个常量,避免两处写死后对不上
    constexpr int kReadTimeoutSec = 210;

    // curl 只认完整 URL:host、port、path 要自己拼起来。
    // 端口写死带上:config.port 默认 443,显式写出来比依赖 curl 的默认端口清楚
    const std::string url =
        "https://" + config.host + ":" + std::to_string(config.port) + config.path;

    // CURL* 用 unique_ptr 管:下面有 5 个 return 点,手写 curl_easy_cleanup
    // 漏一个就是泄漏。curl_easy_init 内部会自动做一次 curl_global_init,
    // 本项目是单线程调用,不需要额外处理
    const auto curl_deleter = [](CURL* h) { curl_easy_cleanup(h); };
    std::unique_ptr<CURL, decltype(curl_deleter)> cli(curl_easy_init(), curl_deleter);
    if (!cli)
    {
        std::cerr << "[请求失败] curl_easy_init() 返回空\n";
        return std::nullopt;
    }

    // 请求头。注意第三条 "Expect:"(空值):curl 对超过 1024 字节的 POST 会自动加
    // "Expect: 100-continue",然后先等最多 1 秒看服务端回不回 100,再发 body。
    // 不少网关/WAF 对这个头处理不当,会直接把连接断掉。给一个空值头是 curl 官方
    // 的禁用写法:整条不发,请求体一次发完。
    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, ("Authorization: Bearer " + config.api_key).c_str());
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Expect:");

    // error_handler_t::replace:非法 UTF-8 换成 U+FFFD 而不是抛异常。
    // 请求体里任何一处编码不合法都不该让进程 abort(输入/文件内容都可能是 GBK)
    const std::string req_stream = req.dump(-1, ' ', false, json::error_handler_t::replace);

    // 计时 + 收字节进度:用来定位「等到超时」到底卡在哪一段
    //   首字节=-1          → 服务端一个字节都没发过来
    //   首字节很小、已收<长度 → 收到了开头,然后停发/被截断
    //   已收=完整长度       → 字节都到了,卡在收尾
    const auto t0 = std::chrono::steady_clock::now();
    long long first_byte_ms = -1;
    std::string resp_body;
    resp_body.reserve(64 * 1024);
    RecvCtx ctx{t0, &first_byte_ms, &resp_body};

    CURL* c = cli.get();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_POST, 1L);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, req_stream.c_str());
    // 显式给长度:POSTFIELDS 默认按 strlen 算。dump 出来的 JSON 里不会有裸 \0,
    // 但把长度写死能省一次 strlen,也避免以后换成二进制体时踩坑
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(req_stream.size()));
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_recv);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);

    // 超时:连接阶段 20s;「读超时」用低速判据模拟 —— 连续 kReadTimeoutSec 秒
    // 平均速度低于 1 B/s 才判定超时。
    // 不用 CURLOPT_TIMEOUT(整个传输的硬上限):服务端慢慢生成、字节一直流回来的
    // 情况不该被误杀;这里要的正是「两次读之间的空闲时间」语义,低速判据才等价
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 20000L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, static_cast<long>(kReadTimeoutSec));

    // 证书校验:默认就是开的,这里显式写出来,防止以后有人手滑改成 0
#ifdef SPRITEAGENT_CA_CERT_FILE
    curl_easy_setopt(c, CURLOPT_CAINFO, SPRITEAGENT_CA_CERT_FILE);
#elif defined(_WIN32)
    // 没指定 CA 文件时用 Windows 系统证书存储(见 load_windows_ca 的注释)。
    // 少了这一步,OpenSSL 后端在 Windows 上一个可信根都没有,握手必然 curl=60
    curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, load_windows_ca);
#endif
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);

    const CURLcode code = curl_easy_perform(c);
    const auto cost_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();

    // 头链表不归 unique_ptr 管,这里手动释放(之后不再用 headers)
    curl_slist_free_all(headers);

    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);

    // 2. HTTP 层
    if (code != CURLE_OK)
    {
        std::cerr << "[请求失败] " << curl_easy_strerror(code) << " (curl="
                  << static_cast<int>(code) << ") 耗时=" << cost_ms << "ms"
                  << " 首字节=" << first_byte_ms << "ms"
                  << " 已收=" << resp_body.size() << "B"
                  << " 读超时=" << kReadTimeoutSec * 1000 << "ms"
                  << " 请求体=" << req_stream.size() << "B"
                  << " 模型=" << config.model << "\n";
        return std::nullopt;
    }
    if (status != 200)
    {
        std::cerr << "[HTTP " << status << "] 耗时=" << cost_ms << "ms 首字节=" << first_byte_ms
                  << "ms 已收=" << resp_body.size() << "B 请求体=" << req_stream.size()
                  << "B 模型=" << config.model << " " << resp_body << "\n";
        return std::nullopt;
    }

    // 3. 解析标准响应体:{"choices":[{"message":{...},"finish_reason":"..."}],...}
    //    注意:用了 WRITEFUNCTION 之后 curl 不会自己攒 body,一律读 resp_body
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
