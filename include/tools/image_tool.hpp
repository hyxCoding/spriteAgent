#pragma once

#include <functional>
#include <string>
#include "llm_client.hpp"

namespace ImageTool {

// 工具入口:入参是 JSON 字符串 {"path":"图片路径","requirement":"图片处理要求"}
// provider 由调用方注入,内部现取一个视觉模型客户端(视觉模型不一定和主代理同一个);
// 传 provider 而不是现成的 client,是为了在没配置时能给出提示,而不是直接 bad_function_call
// 返回视觉模型按要求处理图片后的文本结果
// 失败返回以 "错误:" 开头的说明文本
std::string recognize_image(const std::string& argument, const std::function<LLMClient()>& provider);

}
