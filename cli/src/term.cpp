#include "term.hpp"

#include <cstdlib>
#include <iostream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace cli::term
{

void init()
{
#ifdef _WIN32
#ifdef ENABLE_VIRTUAL_TERMINAL_PROCESSING
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (out != nullptr && out != INVALID_HANDLE_VALUE && GetConsoleMode(out, &mode) != 0)
        SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
#endif
}

bool stdout_is_tty()
{
#ifdef _WIN32
    const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    return h != nullptr && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode) != 0;
#else
    return ::isatty(STDOUT_FILENO) != 0;
#endif
}

bool clear_screen()
{
    std::cout.flush();
#ifdef _WIN32
    const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h == nullptr || h == INVALID_HANDLE_VALUE || GetConsoleMode(h, &mode) == 0)
        return false;

    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(h, &info) == 0)
        return false;

    const DWORD cells = static_cast<DWORD>(info.dwSize.X) * static_cast<DWORD>(info.dwSize.Y);
    DWORD written = 0;
    const COORD home{0, 0};
    FillConsoleOutputCharacterA(h, ' ', cells, home, &written);
    FillConsoleOutputAttribute(h, info.wAttributes, cells, home, &written);
    SetConsoleCursorPosition(h, home);
    return true;
#else
    if (!stdout_is_tty())
        return false;
    std::cout << "\x1b[2J\x1b[H" << std::flush;
    return true;
#endif
}

bool color_enabled()
{
    static const bool on = stdout_is_tty() && std::getenv("NO_COLOR") == nullptr;
    return on;
}

std::string wrap(const std::string& s, const char* code)
{
    if (!color_enabled())
        return s;
    return std::string(code) + s + "\x1b[0m";
}

}  // namespace cli::term
