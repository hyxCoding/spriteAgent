#pragma once

#include <cctype>
#include <string>

// 到处都要用、但谁都不该各写一份的小字符串处理。
// 语义在这里定死一次:小写只处理 ASCII、扩展名不含点和路径、去尾只去指定字符。
// 以前 mime 和 image_tool 各有一份"取扩展名",对 "dir.d/file" 和 ".bashrc"
// 的处理就已经不一样了,这类分歧只该在这里出现一次。
namespace str
{

// ASCII 小写
inline std::string lower(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// 文件名里的扩展名,小写、不含点。没有扩展名返回空串。
// 路径里的点不算扩展名("dir.d/file"),隐藏文件的点也不算(".bashrc")
inline std::string file_ext(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    const auto base = (slash == std::string::npos) ? 0 : slash + 1;
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos || dot <= base)
        return std::string();
    return lower(path.substr(dot + 1));
}

// 去掉尾部的 c
inline std::string rstrip(std::string s, char c)
{
    while (!s.empty() && s.back() == c)
        s.pop_back();
    return s;
}

// 最后一个 '/' 之后的部分;没有 '/' 就原样返回
inline std::string after_last_slash(const std::string& s)
{
    const auto pos = s.find_last_of('/');
    return pos == std::string::npos ? s : s.substr(pos + 1);
}

}  // namespace str
