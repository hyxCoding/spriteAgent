#pragma once

#include <cstddef>
#include <string>

namespace IO
{

std::string read_image_base64(const std::string& path);

// ---------- 文本文件 ----------
// 统一约定:成功返回结果文本,失败返回以 "错误:" 开头的字符串,任何情况都不抛异常

// 按行读取。offset 从 1 开始,limit 是本次最多返回多少行(0 表示用默认值)
std::string read_text(const std::string& path, std::size_t offset, std::size_t limit);

// 整文件写入。append=true 时追加;父目录不存在会自动创建
std::string write_text(const std::string& path, const std::string& content, bool append);

// 建好目标文件的父目录(已存在不算错)。失败时 err 填好以 "错误:" 开头的文本
bool ensure_parent_dir(const std::string& path, std::string& err);

// 原文替换。replace_all=false 时 old_text 必须在文件里唯一匹配
std::string replace_text(const std::string& path,
                         const std::string& old_text,
                         const std::string& new_text,
                         bool replace_all);

// ---------- 注册给模型的工具入口(arguments 是 JSON 字符串) ----------
std::string tool_read_file(const std::string& argument);
std::string tool_write_file(const std::string& argument);
std::string tool_edit_file(const std::string& argument);

}  // namespace IO
