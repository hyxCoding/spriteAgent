#pragma once

#include "config.hpp"
#include <json_fwd.hpp>
#include <optional>
#include <string>

struct LLMClient {
    LLMClient() = default;

    bool needCompaction = false;

    int context_length = 128 * 1024; // 128K上下文

    float compaction_threshold = 0.8f; // 上下文到80%后开始压缩

    LLMConfig config;

    // 发一轮标准 OpenAI /chat/completions 请求
    //   messages: 标准 messages 数组(role/content/tool_calls/tool_call_id)
    //   tools:    标准 tools 数组;传空数组就不带 tools 字段
    // 成功返回 choices[0].message(assistant 的 role/content/tool_calls),失败返回 nullopt
    std::optional<nlohmann::json> chat(const nlohmann::json& messages,
                                       const nlohmann::json& tools);
};
