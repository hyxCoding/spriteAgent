#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/result.hpp"

// 整文件读写
namespace file_io
{

// 单文件默认上限,防误传大文件,不是业务限制
constexpr std::size_t kMaxBytes = 512ull * 1024 * 1024;

// 文件字节数,打不开返回 -1
std::int64_t size(const std::string& path);

// 读整个文件;空文件返回空串(不算失败)。打不开或超限时返回失败
Result<std::string> read_all(const std::string& path, std::size_t max_bytes = kMaxBytes);

}  // namespace file_io
