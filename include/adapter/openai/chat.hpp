#pragma once

#include <memory>

#include "adapter/capability.hpp"
#include "config.hpp"

namespace adapter::openai
{

std::shared_ptr<IChat> make_chat(const LLMConfig& cfg);

}  // namespace adapter::openai
