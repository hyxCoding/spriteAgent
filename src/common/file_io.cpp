#include "common/file_io.hpp"

#include <fstream>
#include <iterator>
#include <utility>

#include "common/encoding.hpp"

namespace file_io
{

std::int64_t size(const std::string& path)
{
    // 走 encoding::to_path:窄字符串在 Windows 上按 ANSI 解释,中文路径会打不开
    std::ifstream f(encoding::to_path(path), std::ios::binary | std::ios::ate);
    if (!f)
        return -1;
    return static_cast<std::int64_t>(f.tellg());
}

Result<std::string> read_all(const std::string& path, std::size_t max_bytes)
{
    const std::int64_t bytes = size(path);
    if (bytes < 0)
        return make_error<std::string>(Err::ToolFailed, "无法打开文件: " + path);

    if (static_cast<std::size_t>(bytes) > max_bytes)
    {
        return make_error<std::string>(Err::ToolFailed,
                                       "文件太大(" + std::to_string(bytes) + " 字节),超过 "
                                           + std::to_string(max_bytes) + " 字节上限");
    }

    std::ifstream f(encoding::to_path(path), std::ios::binary);
    if (!f)
        return make_error<std::string>(Err::ToolFailed, "无法打开文件: " + path);

    std::string out((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return make_value(std::move(out));
}

}  // namespace file_io
