#pragma once

#include <string>

namespace cli::term
{

// 启动时调一次:开启控制台 ANSI 颜色支持。非 Windows 上为空操作
void init();

// 标准输出是否是交互式终端;重定向或管道时为 false
bool stdout_is_tty();

// 清屏并把光标移回左上角。非交互式终端时不做任何事并返回 false
bool clear_screen();

std::string wrap(const std::string& s, const char* code);

inline std::string bold(const std::string& s)
{
    return wrap(s, "\x1b[1m");
}

inline std::string dim(const std::string& s)
{
    return wrap(s, "\x1b[2m");
}

inline std::string cyan(const std::string& s)
{
    return wrap(s, "\x1b[36m");
}

inline std::string green(const std::string& s)
{
    return wrap(s, "\x1b[32m");
}

inline std::string yellow(const std::string& s)
{
    return wrap(s, "\x1b[33m");
}

inline std::string red(const std::string& s)
{
    return wrap(s, "\x1b[31m");
}

inline std::string gray(const std::string& s)
{
    return wrap(s, "\x1b[90m");
}

}  // namespace cli::term
