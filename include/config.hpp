#pragma once
#include <string>

struct LLMConfig
{
    // OpenAI 格式的 base_url,形如 https://api.openai.com/v1。
    // 请求时在它后面拼 /chat/completions,所以这里不带尾部斜杠、也不带该后缀
    std::string base_url;
    std::string model;
    std::string api_key;
};
