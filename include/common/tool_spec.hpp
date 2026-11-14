#pragma once

#include <json.hpp>
#include <string>

// 工具声明:名字 + 描述 + 参数 JSON Schema，与任何协议无关。
//
// 为什么放 common 而不是 adapter:工具层生产它、MCP 层生产它、适配层只是把它
// 编成各协议的 tools 数组。挂在 adapter 下面会让前两层反向依赖适配层 ——
// 一个只想拿 Result<std::string> 的工具头文件,会把 msg / ChatRequest /
// 整个 LLM 领域类型一起拖进来。
//
// parameters 存 JSON 而不是文本:以前每次请求都要 parse 一遍,
// 而且写错时协议层只能静默跳过。
struct ToolSpec
{
    std::string name;
    std::string description;
    nlohmann::json parameters;
};
