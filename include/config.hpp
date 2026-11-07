#pragma once
#include <string>

#include <optional>

struct LLMConfig
{
    // OpenAI 格式的 base_url,形如 https://api.openai.com/v1。
    // 请求时在它后面拼 /chat/completions,所以这里不带尾部斜杠、也不带该后缀
    std::string base_url;
    std::string model;
    std::string api_key;
    std::string protocol; // 协议名,"OpenAI" 等
    bool stream = false;
    int context_length = 128 * 1024;
    float compaction_threshold = 0.8f;
    std::optional<float> temperature;
    std::optional<int> max_tokens;    //单次调用最大输出
};
