#pragma once

// 适配层门面：外部只 include 这一个头，拿到的就是"能发什么请求"这几件事。
// 具体协议(openai/ 之类)、编解码、字段名一律不出现在这里。
#include "adapter/capability.hpp"
#include "adapter/factory.hpp"
#include "adapter/llm_types.hpp"
