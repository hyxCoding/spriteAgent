#include "adapter/mime.hpp"

#include <array>
#include <cctype>
#include <cstddef>

namespace adapter
{

namespace
{

// 反查表：字符 -> 6bit 值，255 表示非法。
// 用表比在循环里查 64 字节的 alphabet 快，也免得处理 char 的有符号问题
std::array<unsigned char, 256> make_decode_table()
{
    std::array<unsigned char, 256> t{};
    t.fill(static_cast<unsigned char>(0xFF));  // 255 表示非法

    const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; ++i)
    {
        // 两步 cast 是给 -Wsign-conversion 看的：char 可能是负的，先转 unsigned char 再转索引
        const auto idx = static_cast<std::size_t>(static_cast<unsigned char>(alphabet[i]));
        t[idx] = static_cast<unsigned char>(i);
    }

    return t;
}

}  // namespace

std::string mime_from_path(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos)
        return "application/octet-stream";

    std::string ext;
    for (std::size_t i = dot + 1; i < path.size(); ++i)
        ext += static_cast<char>(std::tolower(static_cast<unsigned char>(path[i])));

    if (ext == "png")
        return "image/png";
    if (ext == "jpg" || ext == "jpeg")
        return "image/jpeg";
    if (ext == "gif")
        return "image/gif";
    if (ext == "webp")
        return "image/webp";
    if (ext == "bmp")
        return "image/bmp";
    if (ext == "wav")
        return "audio/wav";
    if (ext == "mp3")
        return "audio/mpeg";
    return "application/octet-stream";
}

std::string make_data_url(const std::string& mime, const std::string& base64)
{
    return "data:" + mime + ";base64," + base64;
}

std::string strip_data_url(const std::string& s)
{
    if (s.compare(0, 5, "data:") != 0)
        return s;

    const auto comma = s.find(',');
    if (comma == std::string::npos)
        return s;
    return s.substr(comma + 1);
}

std::optional<std::string> base64_decode(const std::string& s)
{
    static const std::array<unsigned char, 256> table = make_decode_table();

    std::string out;
    out.reserve(s.size() / 4 * 3 + 3);

    unsigned int acc = 0;
    int bits = 0;
    for (const char ch : s)
    {
        const unsigned char c = static_cast<unsigned char>(ch);

        if (c == '=')
            break;  // 尾部的 padding，后面不会有有效数据
        if (std::isspace(c) != 0)
            continue;  // 有些服务端会按行折行

        const unsigned char v = table[c];
        if (v == 255)
            return std::nullopt;

        acc = (acc << 6) | static_cast<unsigned int>(v);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

}  // namespace adapter
