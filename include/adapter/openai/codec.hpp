#pragma once

#include <json.hpp>
#include <vector>

#include "adapter/types.hpp"
#include "message/msg_base.hpp"

// OpenAI 线格式的编解码。所有"内部类型 <-> OpenAI json"的转换只在这里发生，
// 协议实现(chat.cpp / image.cpp)不直接碰字段名。
//
// 现在内部实现直接转调 message.cpp 里已有的函数，零重复；迁移时把那边的实现
// 搬进 codec.cpp，message.cpp 只留 text_of / make_text_message / 落盘。
namespace adapter::openai
{

// msg::Message 数组 -> 标准 messages 数组。序列化不出来的整条跳过
json encode_messages(const std::vector<msg::Message>& msgs);

// ToolSpec 数组 -> 标准 tools 数组。parameters 解析失败的工具跳过
json encode_tools(const std::vector<ToolSpec>& tools);

// /chat/completions 的完整响应 -> 领域类型(取 choices[0].message)
Result<ChatResponse> decode_chat_response(const json& resp);

// usage 字段 -> 统一 Usage。没有就返回 valid=false
Usage decode_usage(const json& resp);

}  // namespace adapter::openai
