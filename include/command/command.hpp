#pragma once

#include <string>

class Agent;

namespace Command {

// 一条输入的处理结果
enum class Result {
    NotCommand,   // 不是命令,原样交给模型
    Handled,      // 是命令且已处理,继续读下一行
    Exit          // 要求退出
};

// 解析并执行一条命令。对外只需要这一个入口。
Result handle(const std::string& input, Agent& agent);

} // namespace Command
