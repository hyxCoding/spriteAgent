#pragma once

#include <functional>
#include <json.hpp>
#include <string>

#include "tools/tool_result.hpp"

// 一个工具的定义。这里刻意不依赖 ToolContext 的完整定义,
// 否则 MCP 层产出 ToolEntry 时会把 llm_client 整条链拉进来。
struct ToolContext;

// 第一个参数是模型给的 arguments 原文(JSON 字符串),第二个是本次调用的环境。
// 不关心环境的实现用 tools.cpp 里的 plain() 包一层
using ToolFn = std::function<ToolResult(const std::string&, ToolContext&)>;

// 一个工具的全部定义。构造完就当常量用,各实例通过 shared_ptr<const ToolEntry> 共享
struct ToolEntry
{
    std::string name;           // 给模型看的名字,也是表里的键
    std::string description;    // 模型靠它判断该不该用这个工具
    nlohmann::json parameters;  // 参数 JSON Schema,已补全 type / properties
    ToolFn fn;
};

// 补全 Schema 必需的 type / properties,其余字段(required 之类)原样保留。
// 内置工具和 MCP 工具共用这一份
nlohmann::json normalize_schema(nlohmann::json schema);

// 把源码里写死的 schema 文本解析成对象,再交给 normalize_schema。
// 写错时打一行 stderr 并退化成"无参数工具",不静默
nlohmann::json make_schema(const char* text);
