#pragma once

#include <optional>
#include <string>

// base64 与 data URL
namespace base64
{

// 标准 base64 解码,忽略空白与换行;遇到非法字符返回 nullopt
std::optional<std::string> decode(const std::string& s);

// 标准 base64 编码,带 = 填充
std::string encode(const std::string& s);

// 拼成 "data:image/png;base64,xxxx"
std::string data_url(const std::string& mime, const std::string& encoded);

}  // namespace base64
