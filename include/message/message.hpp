#pragma once

#include <optional>
#include <string>
#include <vector>

#include "msg_base.hpp"

// 对话上下文：只有纯文本，不掺任何协议细节。
// 内部类型与线格式之间的编解码在 adapter 里，这里只管"存/读历史"。
namespace msg
{

// 造一条纯文本消息
Message make_text_message(Role role, std::string text);

std::optional<Message> get_system_prompt(const std::string& path);

std::optional<std::vector<Message>> load_conversation_history(const std::string& path);

bool save_conversation_history(const std::vector<Message>& msgs, const std::string& path);

}  // namespace msg
