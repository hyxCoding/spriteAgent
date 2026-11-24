#pragma once

#include <functional>
#include <string>

namespace logging
{

enum class Level
{
    Debug,
    Info,
    Warn,
    Error,
};

// 装日志出口。默认没装 —— 核心层跑测试时不往控制台喷任何东西。
// 由 cli 层在启动时设一次,指向 stderr
void set_sink(std::function<void(Level, const std::string&)> sink);

// 没装 sink 时什么也不做。消息不带换行,换行和前缀由 sink 自己决定
void write(Level level, const std::string& msg);

void warn(const std::string& msg);
void error(const std::string& msg);

}  // namespace logging
