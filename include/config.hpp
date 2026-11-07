#pragma once
#include <string>

#include <optional>

struct LLMConfig
{
    std::string base_url;
    std::string model;
    std::string api_key;
    std::string protocol; // 协议名,"OpenAI" 等
    bool stream = false;
    int context_length = 128 * 1024;
    float compaction_threshold = 0.9f;
    std::optional<float> temperature;
    std::optional<int> max_tokens;    //单次调用最大输出
};
