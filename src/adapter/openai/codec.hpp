#pragma once

#include <json.hpp>
#include <optional>
#include <vector>

#include "adapter/llm_types.hpp"
#include "message/msg_base.hpp"

// 【内部头】OpenAI 线格式的编解码，只给 adapter 内部的 chat.cpp / image.cpp 用。
//
// 故意放在 src/ 下而不是 include/：src 是 PRIVATE include 目录，库外(测试、示例、
// 上层模块)根本 include 不到。想让外部用，只能通过 IChat / IImageGen 接口，
// 这样"协议长什么样"永远出不了 adapter。
namespace adapter::openai
{

// 单条消息 -> json。纯文本一定编得出来，没有失败分支
nlohmann::json encode_message(const msg::Message& m);

// json -> Message。role 非法、tool 消息缺 id、assistant 既没文字也没 tool_calls
// 这类脏数据一律返回 nullopt，宁可丢一条也不把坏消息塞进历史
std::optional<msg::Message> decode_message(const nlohmann::json& j);

// Message 数组 -> 标准 messages 数组
nlohmann::json encode_messages(const std::vector<msg::Message>& msgs);

// 单轮多模态的 user 消息：一段文字 + 一张图，content 写成 part 数组。
// 只给 vision 用，不进上下文
nlohmann::json encode_vision_message(const std::string& prompt,
                                     const std::string& image_url,
                                     const std::string& detail);

// 注册表给的中性工具声明 -> OpenAI 标准 tools 数组(适配就发生在这里)。
// parameters 已经是解析好的 JSON,这里不再做任何校验
nlohmann::json encode_tools(const std::vector<ToolSpec>& tools);

// /chat/completions 的完整响应 -> 领域类型(取 choices[0].message)
Result<ChatResponse> decode_chat_response(const nlohmann::json& resp);

// usage 字段 -> 统一 Usage。没有就返回 valid=false
Usage decode_usage(const nlohmann::json& resp);

}  // namespace adapter::openai
