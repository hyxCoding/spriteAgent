#pragma once

#include <string>

namespace ImageTool {

// 工具入口:入参是 JSON 字符串 {"path":"图片路径","requirement":"图片处理要求"}
// 返回视觉模型按要求处理图片后的文本结果
// 失败返回以 "错误:" 开头的说明文本
std::string recognize_image(const std::string& argument);

}
