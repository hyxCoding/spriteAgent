#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

// 编码相关的东西全部集中在这里:控制台代码页、UTF-8 校验、GBK/OEM 转换、中文路径、UTF-8 安全截断。
// 逻辑代码只管调用,不出现 MultiByteToWideChar / CP_ACP / u8path 这类平台细节。
namespace encoding {

// ---------- 控制台 ----------
// 把控制台的输入、输出代码页都设成 UTF-8,程序启动时调一次。
// 非 Windows 上是空操作。注意:stdin 被重定向(管道/文件)时代码页不起作用,
// 那条路靠 to_utf8 兜底。
void setup_console();

// 读一整行,内容保证是合法 UTF-8。返回 false 表示 EOF 或读取失败。
// Windows 上如果 stdin 绑的是真控制台,走 ReadConsoleW 直接取 UTF-16,
// 完全不经过代码页转换(chcp、系统 ACP 都影响不到);否则按字节读 + to_utf8。
bool read_line(std::string& out);

// ---------- 校验 ----------
// 严格结构校验,不抛
bool is_valid_utf8(const std::string& s);

// ---------- 转 UTF-8 ----------
// 不合法字节按哪个代码页解释
enum class Charset {
    Ansi,   // 系统 ANSI 代码页:控制台输入、重定向文件。中文 Windows 上是 GBK
    Oem,    // 控制台 OEM 代码页:子进程输出。中文 Windows 上一般也是 936
};

// 已经是合法 UTF-8 就原样返回;否则按 cs 指定的代码页解成宽字符再转 UTF-8。
// 转换失败时原样返回,绝不抛。
std::string to_utf8(const std::string& s, Charset cs = Charset::Ansi);

// UTF-8 -> 指定代码页的字节(写回 GBK 文件时用,保持文件原编码不变)。
// 目标代码页表示不了的字符替换成 '?',绝不抛。
std::string from_utf8(const std::string& s, Charset cs = Charset::Ansi);

// ---------- 宽窄互转(给 Windows API 用) ----------
std::wstring utf8_to_wide(const std::string& s);
std::string  wide_to_utf8(const std::wstring& w);

// ---------- 中文路径 ----------
// UTF-8 字符串 -> path。非法 UTF-8 返回空 path,调用方自然走"打不开"分支,不抛。
std::filesystem::path to_path(const std::string& s);

// path -> UTF-8 字符串。path::string() 在 Windows 上按 ANSI 转,中文路径会抛。
std::string path_to_utf8(const std::filesystem::path& p);

// ---------- UTF-8 安全截断 ----------
// 截到 n 字节以内,不把多字节字符切成半个
std::string clip_utf8(const std::string& s, std::size_t n);

// 原地去掉尾部不完整的多字节字符(缓冲区被截断之后用)
void trim_utf8_tail(std::string& s);

} // namespace encoding
