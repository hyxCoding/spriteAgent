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

struct ContentPart
{
    enum class Type
    {
        Text,
        ImageUrl,
        Audio,
    } type;
    std::string text;  // Text
    std::string data;  // ImageUrl/Audio 的 data URL 或裸数据
    std::string mime;  // "image/png" / "audio/wav"
    std::string detail;
};

struct ToolCall
{
    std::string id;  // 模型生成,回填 tool 结果时要用
    std::string name;
    std::string arguments;  // JSON 字符串(模型给的是字符串,不是对象)
};

struct Message
{
    Role role;
    std::vector<ContentPart> parts;
    std::vector<ToolCall> tool_calls;  // 仅 Assistant 消息可能有
    std::string tool_call_id;          // 仅 Tool 消息需要,对应上面的 id
};
}  // namespace msg
