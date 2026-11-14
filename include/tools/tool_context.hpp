#pragma once

#include <atomic>
#include <chrono>
#include <optional>

#include "llm_client.hpp"

// 一次工具调用的环境。由 Agent 在每轮 run 开始时造一份,随 execute 传下去。
//
// 不能塞进 Tools 的成员:spawn_subagent 会在外层 execute 未返回时再进一层 run,
// 两层各有各的 Tools 实例,任何"当前调用者"状态一旦变成成员,嵌套就会互相覆盖。
// 所以它跟着调用栈走,而不是跟着工具表走。
struct ToolContext
{
    // 三个外部模型。model 为空 = 没配,工具自己报"未配置"
    LLMClient subagent_client;
    LLMClient vision_client;
    LLMClient image_gen_client;

    // spawn_subagent 的嵌套层数:0 = 主代理,1 = 子代理……
    int depth = 0;

    // 整体超时和取消。两项都由 Tools::execute 在入口统一检查,
    // 工具不许在"已取消 / 已超时"之后还产生副作用
    std::optional<std::chrono::steady_clock::time_point> deadline;
    std::atomic<bool>* cancelled = nullptr;

    // 已过截止时间。没设 deadline 时永远 false
    bool out_of_time() const
    {
        return deadline.has_value() && std::chrono::steady_clock::now() > *deadline;
    }
};
