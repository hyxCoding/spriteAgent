#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "llm_client.hpp"

// 前向声明:工具层只拿指针,不拖 SQLite 头进来
namespace file_index
{
class FileIndex;
}

// ---------- 交互工具的回调契约 ----------
// 终端 IO 在上层,这里只约定传什么、拿回什么;回调为空 = 不支持交互

struct AskRequest
{
    std::string question;
    std::vector<std::string> options;  // 最多 4 个;空 = 纯自由回答
    bool multiple = false;             // true = 允许多选
};

// 返回用户的原始输入。空串 = 没答(回车 / EOF)
using AskHandler = std::function<std::string(const AskRequest&)>;

// 阶段总结:只显示,不落库
using SummaryHandler = std::function<void(const std::string&)>;

// 一次工具调用的环境。由 Agent 在每轮 run 开始时造一份,随 execute 传下去。
// 不放进 Tools 的成员:工具表只负责存和查,运行时状态跟着调用栈走。
struct ToolContext
{
    // 两个外部模型。model 为空 = 没配,工具自己报"未配置"
    LLMClient vision_client;
    LLMClient image_gen_client;

    // 工作目录索引。图片工具只认索引 id,拿它换绝对路径。
    // nullptr = 没启用(工作目录打不开),工具直接报错
    file_index::FileIndex* index = nullptr;

    // 整体超时和取消。两项都由 Tools::execute 在入口统一检查,
    // 工具不许在"已取消 / 已超时"之后还产生副作用
    std::optional<std::chrono::steady_clock::time_point> deadline;
    std::atomic<bool>* cancelled = nullptr;

    // 工具回调。不设 = 当前环境不支持交互,ask_user / report_summary 直接报错
    AskHandler ask;
    SummaryHandler summary;

    // 已过截止时间。没设 deadline 时永远 false
    bool out_of_time() const
    {
        return deadline.has_value() && std::chrono::steady_clock::now() > *deadline;
    }
};
