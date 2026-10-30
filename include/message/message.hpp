#pragma once

#include <json_fwd.hpp>
#include <optional>
#include <string>
#include <vector>

#include "msg_base.hpp"

using nlohmann::json;

namespace msg
{

std::optional<Message> json_to_message(const json& j);

std::optional<json> message_to_json(const Message& m);

// 取消息里所有 Text part 拼成的纯文本(图片/音频 part 直接忽略)
std::string text_of(const Message& m);

// 造一条只含纯文本的消息,省得每处都手写 parts
Message make_text_message(Role role, std::string text);

std::optional<Message> get_system_prompt(const std::string& path);

std::optional<std::vector<Message>> load_conversation_history(const std::string& path);

bool save_conversation_history(const std::vector<Message>& msgs, const std::string& path);

}  // namespace msg
