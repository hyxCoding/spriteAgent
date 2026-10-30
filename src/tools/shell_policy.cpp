#include "tools/shell_policy.hpp"

#include <cctype>
#include <cstdio>
#include <iostream>
#include <utility>

#include "encoding.hpp"

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace
{

std::string to_lower(std::string s)
{
    for (auto& c : s)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool is_word_char(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

}  // namespace

ShellPolicy::ShellPolicy()
    : m_deny{
          // 毁盘/毁系统的,命中直接拒
          "mkfs",
          "dd if=",
          ":(){",
          "> /dev/sd",
          "chmod -r 777 /",
          "format c:",
          "del /f /s /q c:\\",
          "rd /s /q c:\\",
          "shutdown",
          "reboot",
          "poweroff",
          "halt",
      },
      m_ask{
          // 删除/覆盖/提权/下载即执行,命中要确认
          "rm -rf /",
          "rm -fr /",
          "rm ",
          "del ",
          "rmdir ",
          "rd ",
          "mv ",
          "sudo ",
          "curl ",
          "wget ",
          "| sh",
          "| bash",
          "> /etc",
      }
{
}

// 子串匹配,但要求左边界是词边界,否则 "model " 会命中 "del "
bool ShellPolicy::hit(const std::string& cmd, const std::vector<std::string>& patterns)
{
    for (const auto& p : patterns)
    {
        if (p.empty())
            continue;

        std::size_t pos = cmd.find(p);
        while (pos != std::string::npos)
        {
            if (pos == 0 || !is_word_char(cmd[pos - 1]))
                return true;
            pos = cmd.find(p, pos + 1);
        }
    }
    return false;
}

ShellVerdict ShellPolicy::check(const std::string& cmd) const
{
    const std::string lower = to_lower(cmd);
    if (hit(lower, m_deny))
        return ShellVerdict::Deny;
    if (hit(lower, m_ask))
        return ShellVerdict::Ask;
    return ShellVerdict::Allow;
}

bool ShellPolicy::confirm_interactive(const std::string& cmd) const
{
#ifdef _WIN32
    const bool tty = _isatty(_fileno(stdin)) != 0;
#else
    const bool tty = isatty(STDIN_FILENO) != 0;
#endif
    if (!tty)
        return false;  // 非终端一律不确认

    std::cout << "\n[需要确认] 即将执行命令:\n  " << cmd << "\n允许? [y/N] " << std::flush;

    // 走 encoding::read_line 而不是 std::getline:后者和控制台的 ReadConsoleW
    // 是两条独立的读取路径,缓冲不共享,混用会吞掉回车
    std::string line;
    if (!encoding::read_line(line))
        return false;
    return !line.empty() && (line[0] == 'y' || line[0] == 'Y');
}

void ShellPolicy::add_deny(std::string pattern)
{
    m_deny.push_back(to_lower(std::move(pattern)));
}

void ShellPolicy::add_ask(std::string pattern)
{
    m_ask.push_back(to_lower(std::move(pattern)));
}

void ShellPolicy::clear()
{
    m_deny.clear();
    m_ask.clear();
}
