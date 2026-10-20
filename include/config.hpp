#pragma once
#include <string>

struct LLMConfig {
    std::string host    = "api.siliconflow.cn";
    int         port    = 443;
    std::string path    = "/v1/chat/completions";
    std::string model   = "deepseek-ai/DeepSeek-V4-Flash";
    std::string api_key = "sk-uawdocpwtylqsqljxxvsxshyujcvszizjkgtzuxluusqnzew";
};