#pragma once

#include <cstddef>
#include <string>

// 给模型 / 用户看的文本小工具,纯字符串处理
namespace text
{

// 字节数转人话:1.5 KB / 12.3 MB
std::string human_size(std::size_t n);

// UTF-8 安全截断,n 是字节上限;只有真截断时才补 suffix
std::string clip_mark(const std::string& s, std::size_t n, const char* suffix = "...");

}  // namespace text
