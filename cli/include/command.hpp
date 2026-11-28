#pragma once

#include <cstdint>
#include <string>

class Agent;

namespace db
{
class HistoryDb;
}  // namespace db

namespace Command
{

// 一条输入的处理结果
enum class Result
{
    NotCommand,  // 不是命令,原样交给模型
    Handled,     // 是命令且已处理,继续读下一行
    Exit,        // 要求退出
};

// 命令层能碰到的东西:agent 管模型和工具,db + current 管会话。
// db 打不开时 is_open() 为 false,会话类命令据此报错
struct Env
{
    Agent& agent;
    db::HistoryDb& db;
    std::int64_t& current;  // 当前会话 id,0 = 还没有
};

// 解析并执行一条命令。对外只需要这一个入口
Result handle(const std::string& input, Env env);

}  // namespace Command
