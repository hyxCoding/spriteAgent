#include "common/http_client.hpp"

#include <curl/curl.h>

#include <cctype>
#include <chrono>
#include <memory>

#ifdef _WIN32
// curl.h 已经引入 winsock2.h,它必须排在老版 windows.h 之前,顺序不能调换。
// NOMINMAX:windows.h 默认把 min/max 定义成宏,会污染后面的标准头。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
// wincrypt.h 依赖 windows.h 的类型,必须排在它后面;字母序会反过来,故关掉重排。
// clang-format off
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>
#include <windows.h>
#include <wincrypt.h>
// clang-format on
#endif

namespace
{

// 流式时 body 只留头部:正常路径用不上,但状态码非 200 时错误体要能报出来
constexpr std::size_t kStreamCaptureBytes = 4096;

struct RecvCtx
{
    std::chrono::steady_clock::time_point t0;
    long long* first_byte_ms;
    std::string* body;
    std::size_t max_bytes;                           // 0 表示不限
    std::size_t capture_bytes;                       // body 最多攒多少,0 表示不限(非流式)
    std::function<void(std::string_view)> on_chunk;  // 非空 = 流式
    bool too_large;
};

// 每收到一段就记首字节时刻,流式时立刻转交调用方。
// 返回值必须是实际消费的字节数,小于 size*nmemb 会让 curl 判写失败并中止传输。
size_t on_recv(char* ptr, size_t size, size_t nmemb, void* userdata)
{
    auto* ctx = static_cast<RecvCtx*>(userdata);
    const size_t bytes = size * nmemb;

    // 超上限返回 0:curl 会当成写失败中止传输,后面的字节一个都不收。
    // 这里不抛也不 return 部分长度,避免"收了一半还以为成功"
    if (ctx->max_bytes != 0 && ctx->body->size() + bytes > ctx->max_bytes)
    {
        ctx->too_large = true;
        return 0;
    }

    if (*ctx->first_byte_ms < 0)
    {
        *ctx->first_byte_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - ctx->t0)
                                  .count();
    }

    // 先转交,不攒 body
    if (ctx->on_chunk)
        ctx->on_chunk(std::string_view(ptr, bytes));

    if (ctx->capture_bytes == 0 || ctx->body->size() < ctx->capture_bytes)
    {
        const size_t room =
            ctx->capture_bytes == 0 ? bytes : ctx->capture_bytes - ctx->body->size();
        ctx->body->append(ptr, bytes < room ? bytes : room);
    }
    return bytes;
}

// 逐行收响应头。一次请求可能收到多段(100-continue、302 跳转),
// 每见到 "HTTP/" 开头的状态行就清空上一段,最后留下的是最终响应的头
size_t on_header(char* ptr, size_t size, size_t nmemb, void* userdata)
{
    auto* out = static_cast<std::vector<std::pair<std::string, std::string>>*>(userdata);
    const size_t bytes = size * nmemb;
    const std::string line(ptr, bytes);

    if (line.rfind("HTTP/", 0) == 0)
    {
        out->clear();
        return bytes;
    }
    if (line == "\r\n" || line == "\n")
        return bytes;  // 头结束的空行

    const auto colon = line.find(':');
    if (colon == std::string::npos)
        return bytes;

    std::string name = line.substr(0, colon);
    for (char& c : name)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    std::size_t begin = colon + 1;
    while (begin < line.size() && (line[begin] == ' ' || line[begin] == '\t'))
        ++begin;
    std::size_t end = line.size();
    while (end > begin && (line[end - 1] == '\r' || line[end - 1] == '\n'))
        --end;

    out->emplace_back(std::move(name), line.substr(begin, end - begin));
    return bytes;
}

#ifdef _WIN32
// curl + OpenSSL 后端不读 Windows 证书存储,只认 CURLOPT_CAINFO 指向的 bundle,
// 而本项目的 OpenSSL 包里没有 cacert.pem。这里在握手前把系统 ROOT store 逐张灌进去,
// 否则所有 HTTPS 都会失败在 CURLE_PEER_FAILED_VERIFICATION(60)。
CURLcode load_windows_ca(CURL* /*curl*/, void* ssl_ctx, void* /*userptr*/)
{
    auto* ctx = static_cast<SSL_CTX*>(ssl_ctx);
    X509_STORE* store = SSL_CTX_get_cert_store(ctx);
    if (store == nullptr)
        return CURLE_SSL_CACERT_BADFILE;

    HCERTSTORE hstore = CertOpenSystemStoreA(0, "ROOT");
    if (hstore == nullptr)
        return CURLE_SSL_CACERT_BADFILE;

    // 每次传入上一张,内部会释放上一张;传 nullptr 结束
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(hstore, cert)) != nullptr)
    {
        const auto* der = cert->pbCertEncoded;
        X509* x509 = d2i_X509(nullptr, &der, static_cast<long>(cert->cbCertEncoded));
        if (x509 != nullptr)
        {
            // 证书已在 store 里时返回 0,不是错误,但会往错误队列塞一条,清掉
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

namespace
{

// post / get 的公共实现。两者只在"设什么方法"和几个 GET 专属选项上不同,
// 传输、超时、证书、错误处理全部共用,不给 GET 再抄一份
http::Response perform(const http::Request& req, bool use_post)
{
    http::Response res;
    const auto t0 = std::chrono::steady_clock::now();

    // 取消默认值是为了逼调用方按流式 / 非流式分别给值,漏设就是随机超时,
    // 这里直接挡住,免得排查时看不出是超时配置的问题
    if (req.read_timeout_sec <= 0)
    {
        res.error = "read_timeout_sec 必须由调用方设成正数";
        return res;
    }

    // 下面有多个返回点,用 unique_ptr 管,避免漏 cleanup
    const auto curl_deleter = [](CURL* h) { curl_easy_cleanup(h); };
    std::unique_ptr<CURL, decltype(curl_deleter)> handle(curl_easy_init(), curl_deleter);
    if (!handle)
    {
        res.error = "curl_easy_init() 返回空";
        return res;
    }
    CURL* c = handle.get();

    // curl_slist_append 失败时返回 nullptr 并保留原链表,所以用临时变量接
    curl_slist* headers = nullptr;
    const auto append = [&headers](const std::string& line)
    {
        curl_slist* next = curl_slist_append(headers, line.c_str());
        if (next == nullptr)
            return false;
        headers = next;
        return true;
    };

    for (const auto& [name, value] : req.headers)
    {
        if (!append(name + ": " + value))
        {
            curl_slist_free_all(headers);
            res.error = "构造请求头失败";
            return res;
        }
    }

    // POST 超过 1024 字节时 curl 会自动加 "Expect: 100-continue" 并等 1 秒,
    // 不少网关处理不当会直接断连。空值头是官方的禁用写法
    if (use_post && !append("Expect:"))
    {
        curl_slist_free_all(headers);
        res.error = "构造请求头失败";
        return res;
    }

    // 下载图片体积大,按 256KB 预留省掉多次扩容。POST 的 JSON 体一般远小于此,
    // 多占这点内存无所谓,不值得为此再写一个分支。流式下 body 只留头部,不必预留
    if (!req.on_chunk)
        res.body.reserve(256 * 1024);
    RecvCtx ctx{t0,
                &res.first_byte_ms,
                &res.body,
                req.max_bytes,
                req.on_chunk ? kStreamCaptureBytes : 0,
                req.on_chunk,
                false};

    curl_easy_setopt(c, CURLOPT_URL, req.url.c_str());

    if (use_post)
    {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, req.body.c_str());
        // 显式给长度:默认按 strlen 算,省一次 strlen,也避免以后换二进制体时踩坑
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(req.body.size()));
    }
    else
    {
        curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
        // 图片地址经常 302 到 CDN,不跟随只能拿到一个空 body 和状态码 302
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
        // 空串 = 接受 curl 支持的所有编码并自动解压,有些 CDN 默认 gzip
        curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    }
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_recv);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &res.headers);

    // 不用 CURLOPT_TIMEOUT(整个传输的硬上限):服务端慢慢生成、字节一直在流回来的
    // 情况不该被误杀。低速判据才是"两次读之间的空闲时间"语义
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 20000L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, req.read_timeout_sec);

    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
#ifdef _WIN32
    curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, load_windows_ca);
#endif

    const CURLcode code = curl_easy_perform(c);
    res.cost_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();

    curl_slist_free_all(headers);

    res.curl_code = static_cast<int>(code);
    // 超上限时 curl 报的是 CURLE_WRITE_ERROR,但真正原因是我们主动中止。
    // 必须先判这个,否则调用方只会看到一句没有信息量的 "Failed writing received data"
    if (ctx.too_large)
    {
        res.error = "响应体超过 " + std::to_string(req.max_bytes) + " 字节上限,已中止下载";
        return res;
    }
    if (code != CURLE_OK)
    {
        res.error = curl_easy_strerror(code);
        return res;
    }

    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &res.status);
    res.ok = true;
    return res;
}

}  // namespace

namespace http
{

Response post(const Request& req)
{
    return perform(req, /*use_post=*/true);
}

// 下载用。body 字段忽略,其余同 post
Response get(const Request& req)
{
    return perform(req, /*use_post=*/false);
}

}  // namespace http
