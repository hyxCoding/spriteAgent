#pragma once

#include <json.hpp>
#include <string>

// 工具声明:名字 + 描述 + 参数 JSON Schema,与协议无关。
// 工具层和 MCP 层生产它,适配层只负责编成各协议的 tools 数组。
struct ToolSpec
{
    std::string name;
    std::string description;
    nlohmann::json parameters;
};
