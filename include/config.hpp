#pragma once
#include <string>

struct LLMConfig {
    std::string host;
    int         port = 443;
    std::string path;
    std::string model;
    std::string api_key;
};