#include "common/text.hpp"

#include <cstdio>

#include "common/encoding.hpp"

namespace text
{

std::string human_size(std::size_t n)
{
    if (n < 1024)
        return std::to_string(n) + " B";

    char buf[32] = {0};
    const double kb = static_cast<double>(n) / 1024.0;
    if (kb < 1024.0)
    {
        std::snprintf(buf, sizeof(buf), "%.1f KB", kb);
        return buf;
    }
    std::snprintf(buf, sizeof(buf), "%.1f MB", kb / 1024.0);
    return buf;
}

std::string clip_mark(const std::string& s, std::size_t n, const char* suffix)
{
    if (s.size() <= n)
        return s;

    // 必须按 UTF-8 字符边界截:这段文本会进模型上下文,按字节 substr 会把
    // 中文切成半个,留下非法 UTF-8
    return encoding::clip_utf8(s, n) + suffix;
}

}  // namespace text
