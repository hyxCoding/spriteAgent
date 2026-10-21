#pragma once

#include <string>

namespace ImageTool {

// 工具入口:入参是 JSON 字符串 {"path":"图片路径"}
// 返回 data URL: "data:image/png;base64,....",可直接作为图片输入
// 失败返回以 "错误:" 开头的说明文本
std::string read_image_data_url(const std::string& argument);

}
