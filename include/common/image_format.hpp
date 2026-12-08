#pragma once

#include <string>

// 图片格式的几种问法集中在一处。整个程序只支持 png
namespace image_format
{

// 按扩展名给 mime:png 是 image/png,其余一律 application/octet-stream
std::string mime_from_path(const std::string& path);

// 路径扩展名是不是 .png(大小写不敏感)
bool is_png_path(const std::string& path);

}  // namespace image_format
