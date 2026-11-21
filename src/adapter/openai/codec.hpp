#pragma once

#include <functional>
#include <json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "adapter/llm_types.hpp"
#include "common/result.hpp"
#include "message/msg_base.hpp"

// 【内部头】OpenAI 线格式编解码,只给 chat.cpp / image.cpp 用。放 src/ 下,库外 include 不到
namespace adapter::openai
{

// 单条消息 -> json,不会失败
nlohmann::json encode_message(const msg::Message& m);

// json -> Message。role 非法、tool 缺 id 之类的脏数据返回 nullopt
std::optional<msg::Message> decode_message(const nlohmann::json& j);

// Message 数组 -> 标准 messages 数组
nlohmann::json encode_messages(const std::vector<msg::Message>& msgs);

// 单轮多模态的 user 消息:一段文字 + 一张图。只给 vision 用,不进上下文
nlohmann::json encode_vision_message(const std::string& prompt,
                                     const std::string& image_url,
                                     const std::string& detail);

// 中性工具声明 -> OpenAI tools 数组。parameters 已解析过,这里不再校验
nlohmann::json encode_tools(const std::vector<ToolSpec>& tools);

// /chat/completions 的完整响应 -> 领域类型(取 choices[0].message)
Result<ChatResponse> decode_chat_response(const nlohmann::json& resp);

// usage 字段 -> 统一 Usage。没有就返回 valid=false
Usage decode_usage(const nlohmann::json& resp);

// ---------- 流式 ----------

// 流式增量解析器。feed() 喂原始字节,内部按行缓冲 —— TCP 分块会切开一行甚至一个汉字;
// finish() 交出完整消息。任一行解析失败就整轮作废,残缺消息会进上下文
class StreamDecoder
{
   public:
    // on_reasoning 非空时,每解析出一段思考过程就回调一次
    explicit StreamDecoder(std::function<void(const std::string&)> on_reasoning = nullptr);

    void feed(std::string_view raw);

    Result<ChatResponse> finish();

   private:
    void handle_line(const std::string& line);
    void handle_frame(const std::string& data);
    void merge_tool_calls(const nlohmann::json& arr);

    std::function<void(const std::string&)> m_on_reasoning;
    std::string m_pending;  // 还没凑满一行的尾巴
    std::string m_text;
    std::vector<msg::ToolCall> m_calls;  // 按 index 归并
    Usage m_usage;
    std::string m_finish_reason;
    std::string m_error;  // 一旦置位,后面的帧全忽略
};

}  // namespace adapter::openai
