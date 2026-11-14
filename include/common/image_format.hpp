#pragma once

#include <string>

// 图片格式的几种问法集中在一处。以前同一批扩展名散在四个地方:
//   adapter/mime.cpp 的 mime_from_path、image.cpp 的 format_of、
//   image_tool.cpp 的 format_note 和 sniff_image_format,
// 外加 image_tool 里又硬编码了一遍 png/jpg/jpeg/webp 白名单。
namespace image_format
{

// 按扩展名猜 mime,猜不到返回 application/octet-stream
std::string mime_from_path(const std::string& path);

// 识图 / 图生图的输入只认 png/jpg/jpeg/webp。
// 别的格式要先解码再编码才发得出去,不值得,直接让调用方自己转
bool is_supported_input(const std::string& path);

// 按文件头认真实格式,返回 "png" / "jpg" / "webp",认不出返回空串。
// 请求里虽然固定写了 output_format=png,但服务端不一定听,
// 落盘前看一眼,免得写出扩展名骗人的文件
std::string sniff(const std::string& bytes);

}  // namespace image_format
