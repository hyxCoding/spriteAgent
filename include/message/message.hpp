#pragma once

#include <string>

#include "msg_base.hpp"

// 上下文消息的构造。JSON 编解码见 codec.hpp
namespace msg
{

Message make_text_message(Role role, std::string text);

}  // namespace msg
