#pragma once

#include <string>
#include <utility>

// 全项目通用的失败分类与返回值。项目里不抛异常,所有可能失败的操作都走这里。
//
// 刻意不含任何业务概念:工具层、MCP 层、适配层共用同一套 Err,上层才能统一判断
// "该重试还是该报错"。以前它挂在 adapter 下面,导致工具层和 MCP 层为了拿一个
// Result 不得不 include 整个 LLM 适配层。
enum class Err
{
    Ok,
    Transport,    // 连不上 / 超时 / TLS 握手失败
    Auth,         // 401 403，key 或权限问题
    RateLimit,    // 429，可以退避后重试
    Server,       // 5xx，服务端问题，可以重试
    BadResponse,  // 不是 JSON、缺字段、200 里带 error 体
    Unsupported,  // 当前协议没有这个能力
    // 工具自身失败:参数不对、文件不存在、外部条件不满足。
    // 和上面几项互不重叠 —— 工具内部调协议层失败时应当原样带上底层的 Err
    // (key 错了就是 Auth),只有工具自己的判断才用这个
    ToolFailed,
};

// 统一返回包。项目里不抛异常，所有失败都走这里。
template <typename T>
struct Result
{
    Err err = Err::Ok;
    std::string detail;  // 给人看的一句话，直接进 tool result 或日志
    T value{};

    explicit operator bool() const
    {
        return err == Err::Ok;
    }
};

// 造一个失败结果，省得每处都写三行
template <typename T>
Result<T> make_error(Err e, std::string detail)
{
    Result<T> r;
    r.err = e;
    r.detail = std::move(detail);
    return r;
}

// 造一个成功结果。以前每处都写 `Result<T> out; out.value = ...; return out;` 三行,
// 全项目八处
template <typename T>
Result<T> make_value(T value)
{
    Result<T> r;
    r.value = std::move(value);
    return r;
}
