#pragma once

#include <string>
#include <utility>

// 全项目通用的失败分类与返回值。不抛异常,所有可能失败的操作都走这里。
// 不含任何业务概念,工具层 / MCP 层 / 适配层共用同一套 Err。
enum class Err
{
    Ok,
    Transport,    // 连不上 / 超时 / TLS 失败
    Auth,         // 401 / 403,key 或权限问题
    RateLimit,    // 429,可退避重试
    Server,       // 5xx,可重试
    BadResponse,  // 非 JSON、缺字段、200 里带 error 体
    Unsupported,  // 当前协议没有这个能力
    ToolFailed,   // 工具自身判断失败:参数错、文件不存在等
    Storage,      // 数据库 / 磁盘读写失败,或存下来的数据坏了
};

// 统一返回包。
template <typename T>
struct Result
{
    Err err = Err::Ok;
    std::string detail;  // 给人看的一句话,直接进 tool result 或日志
    T value{};

    explicit operator bool() const
    {
        return err == Err::Ok;
    }
};

template <typename T>
Result<T> make_error(Err e, std::string detail)
{
    Result<T> r;
    r.err = e;
    r.detail = std::move(detail);
    return r;
}

template <typename T>
Result<T> make_value(T value)
{
    Result<T> r;
    r.value = std::move(value);
    return r;
}
