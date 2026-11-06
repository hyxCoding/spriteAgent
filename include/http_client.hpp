#pragma once

#include <string>
#include <utility>
#include <vector>

// 一次 HTTP POST 的入参和结果。
// curl 的类型(CURL*、curl_slist、CURLcode)不出现在这里 —— 换传输实现只动 .cpp。
namespace http
{

struct Request
{
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;  // 名字: 值
    std::string body;
    long read_timeout_sec = 210;  // 连续这么多秒平均速度低于 1 B/s 就判超时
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
};

// 发一次 POST。传输失败返回 ok=false,不抛异常。
Response post(const Request& req);

}  // namespace http
