#pragma once

#include <optional>
#include <string>

// 图片/音频与线格式之间的小工具：mime 推断、data URL 拼拆、base64 解码。
// ImageTool 原来那份 mime_from_path 已经删掉换成这里，不要再两边各留一份
namespace adapter
{

// 按扩展名猜 mime，猜不到返回 application/octet-stream
std::string mime_from_path(const std::string& path);

// 反过来：按文件头几个字节判断真实格式，返回 "png" / "jpg" / "webp"，认不出返回空串。
// 生图接口不一定听 output_format，落盘前用它核对扩展名，
// 否则会写出一个扩展名和内容对不上的文件，后面所有工具都按错解码器读
std::string sniff_image_ext(const std::string& bytes);

// 拼成 "data:image/png;base64,xxxx"。vision 请求的 image_url.url 要这个形状
std::string make_data_url(const std::string& mime, const std::string& base64);

// 剥掉 data URL 前缀只留 base64 部分；不带前缀时原样返回
std::string strip_data_url(const std::string& s);

// 标准 base64 解码，忽略空白与换行。遇到非法字符返回 nullopt。
// 图片生成的响应是 base64，落盘前要用它
std::optional<std::string> base64_decode(const std::string& s);

}  // namespace adapter
