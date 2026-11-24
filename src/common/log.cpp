#include "common/log.hpp"

#include <utility>

namespace logging
{

namespace
{

// 函数内 static:避开跨翻译单元静态初始化顺序问题。
// 核心层有可能在别的静态初始化期间就调 write
std::function<void(Level, const std::string&)>& sink()
{
    static std::function<void(Level, const std::string&)> s;
    return s;
}

}  // namespace

void set_sink(std::function<void(Level, const std::string&)> s)
{
    sink() = std::move(s);
}

void write(Level level, const std::string& msg)
{
    if (sink())
        sink()(level, msg);
}

void warn(const std::string& msg)
{
    write(Level::Warn, msg);
}

void error(const std::string& msg)
{
    write(Level::Error, msg);
}

}  // namespace logging
