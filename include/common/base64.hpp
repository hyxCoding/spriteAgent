#pragma once

#include <optional>
#include <string>

// base64 与 data URL。
// 以前有两份编码实现:adapter/mime.cpp 手写表驱动,io_tools.cpp 用 OpenSSL
// EVP_EncodeBlock —— 同一件事,一份还额外依赖 OpenSSL。现在只留手写这份。
namespace base64
{

// 标准 base64 解码,忽略空白与换行。遇到非法字符返回 nullopt
std::optional<std::string> decode(const std::string& s);

// 标准 base64 编码,带 = 填充
std::string encode(const std::string& s);

// 拼成 "data:image/png;base64,xxxx"。
// vision 请求的 image_url.url、图生图的 image 字段都是这个形状,
// 两个调用点分别是 image_tool 和 openai/image
std::string data_url(const std::string& mime, const std::string& encoded);

}  // namespace base64
