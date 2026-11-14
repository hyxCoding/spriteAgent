#pragma once

#include <optional>
#include <string>
#include <vector>

#include "msg_base.hpp"

// 上下文的存 / 读。与线格式之间的编解码在 adapter 里,这里只管历史本身
namespace msg
{

Message make_text_message(Role role, std::string text);

std::optional<Message> get_system_prompt(const std::string& path);

std::optional<std::vector<Message>> load_conversation_history(const std::string& path);

bool save_conversation_history(const std::vector<Message>& msgs, const std::string& path);

}  // namespace msg
