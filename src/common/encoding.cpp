#include "common/encoding.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <exception>
#include <iostream>

namespace encoding
{

// ---------- 控制台 ----------
void setup_console()
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);  // 输出:控制台默认是 OEM 代码页(中文机器 936)
    SetConsoleCP(CP_UTF8);        // 输入:getline 读中文也按 UTF-8 解
#endif
}

bool read_line(std::string& out)
{
    out.clear();

#ifdef _WIN32
    const HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (h != nullptr && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode) != 0)
    {
        // 真控制台(含 ConPTY 伪控制台):conhost 的输入缓冲区本来就是 UTF-16,
        // 直接取原件,不经过"代码页 → ANSI 字节"那一步。
        // 这样 chcp 是 936 还是 65001、系统 ACP 是多少,都影响不到这里
        std::wstring line;
        wchar_t buf = 0;
        bool eof = false;

        for (;;)
        {
            DWORD n = 0;
            if (ReadConsoleW(h, &buf, 1, &n, nullptr) == 0 || n != 1)
            {
                eof = true;
                break;
            }
            if (buf == L'\n')
                break;  // 行尾:吃掉,不算内容
            if (buf != L'\r')
                line.push_back(buf);
        }

        if (eof && line.empty())
            return false;  // 行首 Ctrl+Z:当 EOF 处理
        out = wide_to_utf8(line);
        return true;
    }
#endif

    // 非控制台(重定向/管道)或非 Windows:按字节读,再兜底转码
    if (!std::getline(std::cin, out))
        return false;
    out = to_utf8(out);
    return true;
}

// ---------- 校验 ----------
bool is_valid_utf8(const std::string& s)
{
    std::size_t i = 0;
    while (i < s.size())
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t len = 0;
        if (c < 0x80)
            len = 1;
        else if ((c & 0xE0) == 0xC0)
            len = 2;
        else if ((c & 0xF0) == 0xE0)
            len = 3;
        else if ((c & 0xF8) == 0xF0)
            len = 4;
        else
            return false;

        if (i + len > s.size())
            return false;
        for (std::size_t k = 1; k < len; ++k)
        {
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80)
                return false;
        }
        i += len;
    }
    return true;
}

// ---------- 宽窄互转 ----------
#ifdef _WIN32

std::wstring utf8_to_wide(const std::string& s)
{
    if (s.empty())
        return std::wstring();

    const int wlen =
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (wlen <= 0)
        return std::wstring();

    std::wstring w(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), wlen);
    return w;
}

std::string wide_to_utf8(const std::wstring& w)
{
    if (w.empty())
        return std::string();

    const int n = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return std::string();

    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

#else

// 非 Windows:自己解 UTF-8。Linux 上 wchar_t 是 32 位,一个 wchar_t 放一个码点
std::wstring utf8_to_wide(const std::string& s)
{
    std::wstring w;
    w.reserve(s.size());

    std::size_t i = 0;
    while (i < s.size())
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        unsigned int cp = 0;
        std::size_t len = 0;
        if (c < 0x80)
        {
            cp = c;
            len = 1;
        }
        else if ((c & 0xE0) == 0xC0)
        {
            cp = c & 0x1Fu;
            len = 2;
        }
        else if ((c & 0xF0) == 0xE0)
        {
            cp = c & 0x0Fu;
            len = 3;
        }
        else if ((c & 0xF8) == 0xF0)
        {
            cp = c & 0x07u;
            len = 4;
        }
        else
        {
            cp = 0xFFFDu;
            len = 1;
        }

        if (i + len > s.size())
        {
            cp = 0xFFFDu;
            len = 1;
        }
        else
        {
            for (std::size_t k = 1; k < len; ++k)
            {
                cp = (cp << 6)
                     | (static_cast<unsigned int>(static_cast<unsigned char>(s[i + k])) & 0x3Fu);
            }
        }
        w.push_back(static_cast<wchar_t>(cp));
        i += len;
    }
    return w;
}

std::string wide_to_utf8(const std::wstring& w)
{
    std::string s;
    s.reserve(w.size() * 3);

    for (const wchar_t wc : w)
    {
        const unsigned int cp = static_cast<unsigned int>(wc);
        if (cp < 0x80u)
        {
            s.push_back(static_cast<char>(cp));
        }
        else if (cp < 0x800u)
        {
            s.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
        else if (cp < 0x10000u)
        {
            s.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            s.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
        else
        {
            s.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            s.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            s.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return s;
}

#endif

// ---------- 转 UTF-8 ----------
std::string to_utf8(const std::string& s, Charset cs)
{
    if (is_valid_utf8(s))
        return s;  // 已经是 UTF-8,一个字节都不动
    if (s.empty())
        return s;

#ifdef _WIN32
    const UINT cp = (cs == Charset::Oem) ? CP_OEMCP : CP_ACP;

    // dwFlags 用 0:解不了的字节替换掉而不是整段失败,保证任何输入都能得到结果
    const int wlen = MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (wlen <= 0)
        return s;

    std::wstring w(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), w.data(), wlen);
    return wide_to_utf8(w);
#else
    (void)cs;  // 非 Windows 上不猜编码,原样返回
    return s;
#endif
}

// ---------- 从 UTF-8 转出去 ----------
std::string from_utf8(const std::string& s, Charset cs)
{
    if (s.empty())
        return s;

#ifdef _WIN32
    const std::wstring w = utf8_to_wide(s);
    if (w.empty())
        return s;

    // cp 是 ANSI/OEM 时 dwFlags 必须为 0(不能传 WC_ERR_INVALID_CHARS)。
    // 表示不了的字符由系统替换成 '?',不会失败
    const UINT cp = (cs == Charset::Oem) ? CP_OEMCP : CP_ACP;
    const int n = WideCharToMultiByte(
        cp, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return s;

    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(
        cp, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    (void)cs;  // 非 Windows 上内部一律 UTF-8,不需要往回转
    return s;
#endif
}

// ---------- 中文路径 ----------
std::filesystem::path to_path(const std::string& s)
{
    try
    {
        return std::filesystem::u8path(s);
    }
    catch (const std::exception&)
    {
        return std::filesystem::path();  // 非法 UTF-8:空 path,打开自然失败
    }
}

std::string path_to_utf8(const std::filesystem::path& p)
{
    const auto& u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

// ---------- UTF-8 安全截断 ----------
std::string clip_utf8(const std::string& s, std::size_t n)
{
    if (s.size() <= n)
        return s;

    std::size_t cut = n;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
        --cut;
    return s.substr(0, cut);
}

void trim_utf8_tail(std::string& s)
{
    std::size_t i = s.size();
    std::size_t back = 0;
    while (i > 0 && back < 3 && (static_cast<unsigned char>(s[i - 1]) & 0xC0) == 0x80)
    {
        --i;
        ++back;
    }
    if (i == 0)
        return;

    const unsigned char lead = static_cast<unsigned char>(s[i - 1]);
    std::size_t need = 0;
    if ((lead & 0x80) == 0x00)
        need = 1;
    else if ((lead & 0xE0) == 0xC0)
        need = 2;
    else if ((lead & 0xF0) == 0xE0)
        need = 3;
    else if ((lead & 0xF8) == 0xF0)
        need = 4;

    if (need == 0 || s.size() - (i - 1) < need)
    {
        s.erase(i - 1);  // 尾部字符不完整或首字节非法,整段丢掉
    }
}

}  // namespace encoding
