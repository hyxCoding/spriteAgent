#include "common/base64.hpp"

#include <array>
#include <cctype>
#include <cstddef>

namespace base64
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

std::optional<std::string> decode(const std::string& s)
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

std::string encode(const std::string& s)
{
    static const char* alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string out;
    out.reserve((s.size() + 2) / 3 * 4);

    std::size_t i = 0;
    for (; i + 3 <= s.size(); i += 3)
    {
        const auto a = static_cast<unsigned char>(s[i]);
        const auto b = static_cast<unsigned char>(s[i + 1]);
        const auto c = static_cast<unsigned char>(s[i + 2]);

        out.push_back(alphabet[a >> 2]);
        out.push_back(alphabet[((a & 0x03) << 4) | (b >> 4)]);
        out.push_back(alphabet[((b & 0x0F) << 2) | (c >> 6)]);
        out.push_back(alphabet[c & 0x3F]);
    }

    // 尾部剩 1 或 2 个字节：补 = 凑满 4 的倍数
    const std::size_t rest = s.size() - i;
    if (rest == 1)
    {
        const auto a = static_cast<unsigned char>(s[i]);
        out.push_back(alphabet[a >> 2]);
        out.push_back(alphabet[(a & 0x03) << 4]);
        out += "==";
    }
    else if (rest == 2)
    {
        const auto a = static_cast<unsigned char>(s[i]);
        const auto b = static_cast<unsigned char>(s[i + 1]);
        out.push_back(alphabet[a >> 2]);
        out.push_back(alphabet[((a & 0x03) << 4) | (b >> 4)]);
        out.push_back(alphabet[(b & 0x0F) << 2]);
        out.push_back('=');
    }

    return out;
}

std::string data_url(const std::string& mime, const std::string& encoded)
{
    return "data:" + mime + ";base64," + encoded;
}

}  // namespace base64
