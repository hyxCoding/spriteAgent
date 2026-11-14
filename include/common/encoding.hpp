#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

// 编码相关的平台细节:控制台代码页、UTF-8 校验、GBK/OEM 转换、中文路径、安全截断。
// 逻辑代码只调这里,不出现 MultiByteToWideChar / CP_ACP / u8path。
namespace encoding
{

// ---------- 控制台 ----------

// 把控制台输入输出代码页设成 UTF-8,启动时调一次。非 Windows 上为空操作
void setup_console();

// 读一整行,内容保证是合法 UTF-8。返回 false 表示 EOF 或读失败。
// Windows 真控制台上走 ReadConsoleW 直接取 UTF-16,不受代码页影响
bool read_line(std::string& out);

// ---------- 校验 ----------

// 严格结构校验,不抛
bool is_valid_utf8(const std::string& s);

// ---------- 转 UTF-8 ----------

// 不合法字节按哪个代码页解释
enum class Charset
{
    Ansi,  // 系统 ANSI 代码页:控制台输入、重定向文件。中文 Windows 上是 GBK
    Oem,   // 控制台 OEM 代码页:子进程输出
};

// 已是合法 UTF-8 就原样返回,否则按 cs 解成宽字符再转。失败时原样返回,不抛
std::string to_utf8(const std::string& s, Charset cs = Charset::Ansi);

// UTF-8 -> 指定代码页的字节(写回 GBK 文件时用)。
// 目标代码页表示不了的字符换成 '?',不抛
std::string from_utf8(const std::string& s, Charset cs = Charset::Ansi);

// ---------- 宽窄互转 ----------

std::wstring utf8_to_wide(const std::string& s);
std::string wide_to_utf8(const std::wstring& w);

// ---------- 中文路径 ----------

// UTF-8 -> path。非法 UTF-8 返回空 path,调用方自然走"打不开"分支
std::filesystem::path to_path(const std::string& s);

// path -> UTF-8。path::string() 在 Windows 上按 ANSI 转,中文路径会抛
std::string path_to_utf8(const std::filesystem::path& p);

// ---------- UTF-8 安全截断 ----------

// 截到 n 字节以内,不切半个多字节字符
std::string clip_utf8(const std::string& s, std::size_t n);

// 原地去掉尾部不完整的多字节字符
void trim_utf8_tail(std::string& s);

}  // namespace encoding
