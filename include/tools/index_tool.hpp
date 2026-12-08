#pragma once

#include <string>

#include "tools/tool_result.hpp"

struct ToolContext;

// 文件索引工具。模型看不到文件系统,只能通过这三个工具知道工作目录里有什么图。
//
// 约定:
//   * 只读或只改索引库,不碰图片文件本身;
//   * id 区分大小写,抄错就是查不到;
//   * 失败返回失败的 ToolResult,detail 不带 "错误:" 前缀,不抛。
namespace IndexTool
{

// {"missing_only"?,"limit"?} -> 全部索引(相对路径升序),描述截到 30 字
ToolResult list(const std::string& argument, const ToolContext& ctx);

// {"ids":[...]} -> 每条完整描述。查不到的只报个数
ToolResult get(const std::string& argument, const ToolContext& ctx);

// {"items":[{"id","description"}...]} -> 批量写描述
ToolResult set_description(const std::string& argument, const ToolContext& ctx);

}  // namespace IndexTool
