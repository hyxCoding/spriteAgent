#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/result.hpp"

// 整文件读写。以前 io_tools / image_tool / image 各有一份
// "to_path 打开 -> tellg -> 判上限 -> 读" 的完整实现,连上限常量都各写一个。
namespace file_io
{

// 单个文件的默认上限。512MB 是"误传大文件"的兜底,不是业务限制
constexpr std::size_t kMaxBytes = 512ull * 1024 * 1024;

// 文件字节数。打不开返回 -1
std::int64_t size(const std::string& path);

// 读整个文件为字节。空文件返回空串(不算失败,调用方自己判断空是否合法)。
// 打不开或超过 max_bytes 时返回失败,detail 是给人看的一句话
Result<std::string> read_all(const std::string& path, std::size_t max_bytes = kMaxBytes);

}  // namespace file_io
