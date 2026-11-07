#pragma once

#include <string>
#include <vector>

enum class Role
{
    System,
    User,
    Assistant,
    Tool,
};

namespace msg
{

struct ToolCall
{
    std::string id;  // 模型生成,回填 tool 结果时要用
    std::string name;
    std::string arguments;  // JSON 字符串(模型给的是字符串,不是对象)
};

// 对话上下文里只有纯文本。
// 这样上下文体积只跟文字量有关，换模型、换协议都不用重新编码历史。
struct Message
{
    Role role = Role::System;
    std::string text;
    std::vector<ToolCall> tool_calls;  // 仅 Assistant 消息可能有
    std::string tool_call_id;          // 仅 Tool 消息需要,对应上面的 id
};

}  // namespace msg
