#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// 一次 HTTP 请求的入参和结果。curl 的类型不出现在这里,换传输只动 .cpp
namespace http
{

struct Request
{
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;  // 名字: 值
    std::string body;                                          // 只有 post 用
    // 读超时(秒),必须由调用方设置。curl 的语义是"连续这么多秒平均速度
    // 低于 1 B/s 就判超时",不是整个传输的硬上限。0 或负数会被拒绝
    long read_timeout_sec = 0;
    // 响应体上限,超了中止传输。0 表示不限。
    // 下载远程图片这种 URL 由服务端给的场景必须设,否则坏地址能吃光内存
    std::size_t max_bytes = 0;

    // 非空 = 流式:每收到一段字节立刻回调,可能是半个字符或半行 JSON。
    // 设了它以后 body 只留头部用于报错;回调与 curl_easy_perform 同线程,不用加锁
    std::function<void(std::string_view)> on_chunk;
};

struct Response
{
    bool ok = false;    // 传输层是否成功;HTTP 4xx/5xx 也算成功,看 status
    int curl_code = 0;  // CURLE_* 的数值,ok=true 时是 0
    std::string error;  // ok=false 时的错误描述
    long status = 0;    // HTTP 状态码
    std::string body;
    long long cost_ms = 0;
    long long first_byte_ms = -1;  // 首字节耗时,-1 表示一个字节都没收到

    // 响应头,名字统一小写,值去掉首尾空白,重定向只保留最后一段。
    // MCP 的 Mcp-Session-Id 在这里面
    std::vector<std::pair<std::string, std::string>> headers;
};

// 发一次 POST。传输失败返回 ok=false,不抛
Response post(const Request& req);

// 发一次 GET(自动跟随 302、自动解压),body 被忽略。响应体按字节收
Response get(const Request& req);

}  // namespace http
