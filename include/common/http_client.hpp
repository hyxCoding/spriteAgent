#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

// 一次 HTTP 请求的入参和结果。
// curl 的类型(CURL*、curl_slist、CURLcode)不出现在这里 —— 换传输实现只动 .cpp。
namespace http
{

struct Request
{
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;  // 名字: 值
    std::string body;                                          // 只有 post 用
    long read_timeout_sec = 210;  // 连续这么多秒平均速度低于 1 B/s 就判超时
    // 响应体字节上限,超了直接中止传输。0 表示不限。
    // 下载远程图片这种"URL 由服务端给"的场景必须设,否则一个坏地址能把内存吃光
    std::size_t max_bytes = 0;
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

    // 响应头,名字统一转小写,值去掉首尾空白。重定向只保留最后一段。
    // MCP 的 Mcp-Session-Id 就在这里面,没有它 Streamable HTTP 连不上
    std::vector<std::pair<std::string, std::string>> headers;
};

// 发一次 POST。传输失败返回 ok=false,不抛异常。
Response post(const Request& req);

// 发一次 GET(自动跟随 302,自动解压)。body 字段被忽略。
// 传输失败返回 ok=false,不抛异常。响应体可能是二进制,按字节收
Response get(const Request& req);

}  // namespace http
