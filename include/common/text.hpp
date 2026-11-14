#pragma once

#include <cstddef>
#include <string>

// 给模型 / 用户看的文本小工具。都是纯字符串处理,不含业务语义
namespace text
{

// 字节数转人话:1.5 KB / 12.3 MB。
// 以前 image_tool 和 mcp_client 各写一份,一个带小数、一个整数截断,
// 同一个工具结果里出现两种风格
std::string human_size(std::size_t n);

// UTF-8 安全截断并补后缀。n 是字节上限,只有真截断时才加 suffix。
// 底层是 encoding::clip_utf8,这里只负责补那句提示 ——
// 以前 agent / wire / mcp_client / process_runner 各拼一遍
std::string clip_mark(const std::string& s, std::size_t n, const char* suffix = "...");

}  // namespace text
