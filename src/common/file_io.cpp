#include "common/file_io.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

#include "common/encoding.hpp"

namespace fs = std::filesystem;

namespace file_io
{

bool ensure_parent_dir(const std::string& path, std::string& err)
{
    // 中文路径统一走 encoding,别让 filesystem 按 ANSI 解释
    const fs::path p = encoding::to_path(path);
    if (p.empty())
    {
        err = "路径不是合法的 UTF-8: " + path;
        return false;
    }
    if (!p.has_parent_path())
        return true;

    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);  // 已存在不算错
    if (ec)
    {
        err = "无法创建目录 " + encoding::path_to_utf8(p.parent_path()) + ": " + ec.message();
        return false;
    }
    return true;
}

Result<std::string> read_all(const std::string& path, std::size_t max_bytes)
{
    const fs::path p = encoding::to_path(path);

    std::error_code ec;
    const auto bytes = fs::file_size(p, ec);
    if (ec)
        return make_error<std::string>(Err::ToolFailed, "无法打开文件: " + path);

    if (bytes > max_bytes)
    {
        return make_error<std::string>(Err::ToolFailed,
                                       "文件太大(" + std::to_string(bytes) + " 字节),超过 "
                                           + std::to_string(max_bytes) + " 字节上限");
    }

    std::ifstream f(p, std::ios::binary);
    if (!f)
        return make_error<std::string>(Err::ToolFailed, "无法打开文件: " + path);

    std::string out((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return make_value(std::move(out));
}

}  // namespace file_io
