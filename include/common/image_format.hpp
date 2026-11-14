#pragma once

#include <string>

// 图片格式的几种问法集中在一处
namespace image_format
{

// 按扩展名猜 mime,猜不到返回 application/octet-stream
std::string mime_from_path(const std::string& path);

// 识图 / 图生图的输入只认 png/jpg/jpeg/webp,其他格式要调用方先自己转
bool is_supported_input(const std::string& path);

// 按文件头认真实格式,返回 "png" / "jpg" / "webp",认不出返回空串。
// 服务端不一定听 output_format,落盘前用它核对扩展名
std::string sniff(const std::string& bytes);

}  // namespace image_format
