#pragma once

#include <string>
#include <utility>

#include "adapter/types.hpp"

// 工具层的统一返回类型。
//
// 关键约定:detail 里**不带** "错误:" 前缀。那个前缀是给模型看的协议约定
// (模型靠它区分"工具成功"和"工具失败"),由 Agent 写回 role=tool 消息时
// 统一加一次 —— 以前散在 69 处各拼一遍,现在只有一处。
using ToolResult = adapter::Result<std::string>;

// 成功:value 是给模型看的结果文本
inline ToolResult tool_ok(std::string value)
{
    ToolResult r;
    r.value = std::move(value);
    return r;
}

// 失败:工具自己的判断(参数错、文件不存在……)
inline ToolResult tool_fail(std::string detail)
{
    return adapter::make_error<std::string>(adapter::Err::ToolFailed, std::move(detail));
}

// 失败:失败原因是底层协议调用。把 Err 原样带上去,上层才能区分
// "key 错了(Auth)"和"文件不存在(ToolFailed)"
inline ToolResult tool_fail(adapter::Err e, std::string detail)
{
    return adapter::make_error<std::string>(e, std::move(detail));
}
