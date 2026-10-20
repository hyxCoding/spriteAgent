#pragma once

#include "config.hpp"

struct LLMClient {
    LLMClient() = default;

    LLMConfig config;
    std::string chat( const std::string& msg);
};  