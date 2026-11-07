#pragma once

#include <json_fwd.hpp>
#include <vector>

#include "adapter/types.hpp"

// 过渡用的桥接：Tools::schema() 现在还吐 OpenAI 形状的 tools 数组
// ([{"type":"function","function":{"name","description","parameters"}}])，
// 这里转成与协议无关的 ToolSpec，让 Agent 不用认识那个形状。
// 等 tools 模块改成直接返回 ToolSpec 之后，删掉这个文件。
namespace adapter
{

std::vector<ToolSpec> tools_from_schema(const nlohmann::json& schema);

}  // namespace adapter
