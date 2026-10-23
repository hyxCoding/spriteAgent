#include "tools/io_tools.hpp"
#include <json.hpp>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>
#include <openssl/evp.h>

using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// 文本文件上限:再大就不读了,免得一次扫几百 MB
constexpr std::uintmax_t kMaxBytes     = 512ull * 1024 * 1024;
constexpr std::size_t    kDefaultLines = 2000;   // read_file 默认返回行数
constexpr std::size_t    kMaxLines     = 5000;   // read_file 单次返回行数上限

// 取文件大小(不打开就失败返回 -1)。只用 ifstream,不碰 filesystem 的 path 构造
std::streamoff file_size(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return -1;
    return f.tellg();
}

// 读整个文件(二进制,原样保留换行)。失败返回 false 并填 err
bool load_file(const std::string& path, std::string& out, std::string& err) {
    const std::streamoff size = file_size(path);
    if (size < 0) {
        err = "错误:无法打开文件: " + path;
        return false;
    }
    if (static_cast<std::uintmax_t>(size) > kMaxBytes) {
        err = "错误:文件太大(" + std::to_string(size) + " 字节),超过 " +
              std::to_string(kMaxBytes) + " 字节上限";
        return false;
    }

    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "错误:无法打开文件: " + path;
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// 行号右对齐,读出来的内容更容易按行对照
std::string pad_no(std::size_t n, std::size_t width) {
    std::string s = std::to_string(n);
    if (s.size() < width) {
        s.insert(0, width - s.size(), ' ');
    }
    return s;
}

// ---------- 工具参数小工具 ----------

bool parse_args(const std::string& argument, json& j) {
    j = json::parse(argument, nullptr, false);
    return !j.is_discarded() && j.is_object();
}

// 必填字符串(允许空串)
bool need_str(const json& j, const char* key, std::string& out) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return false;
    out = it->get<std::string>();
    return true;
}

// 可选非负整数,缺省用 def;给了但不是非负整数返回 false
bool opt_size(const json& j, const char* key, std::size_t def, std::size_t& out) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) {
        out = def;
        return true;
    }
    if (it->is_number_unsigned()) {      // 先判无符号,避免 get<long long> 溢出抛异常
        out = static_cast<std::size_t>(it->get<unsigned long long>());
        return true;
    }
    if (it->is_number_integer()) {
        const long long v = it->get<long long>();
        if (v < 0) return false;
        out = static_cast<std::size_t>(v);
        return true;
    }
    return false;
}

bool opt_bool(const json& j, const char* key, bool def, bool& out) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) {
        out = def;
        return true;
    }
    if (!it->is_boolean()) return false;
    out = it->get<bool>();
    return true;
}

} // namespace

std::string IO::read_image_base64(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return "";

    std::streamsize size = f.tellg();
    if (size <= 0) return "";          // 空文件或取大小失败
    f.seekg(0, std::ios::beg);

    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!f.read(reinterpret_cast<char*>(data.data()), size)) {
        return "";
    }

    size_t out_len = 4 * ((data.size() + 2) / 3);
    std::string out(out_len, '\0');

    int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(&out[0]),
        data.data(),
        static_cast<int>(data.size()));

    if (written < 0) return "";
    out.resize(static_cast<size_t>(written));
    return out;
}

std::string IO::read_text(const std::string& path, std::size_t offset, std::size_t limit) {
    const std::streamoff size = file_size(path);
    if (size < 0) return "错误:无法打开文件: " + path;
    if (static_cast<std::uintmax_t>(size) > kMaxBytes) {
        return "错误:文件太大(" + std::to_string(size) + " 字节),超过 " +
               std::to_string(kMaxBytes) + " 字节上限";
    }

    std::ifstream f(path, std::ios::binary);
    if (!f) return "错误:无法打开文件: " + path;

    if (limit == 0)        limit = kDefaultLines;
    if (limit > kMaxLines) limit = kMaxLines;

    const std::size_t first = (offset < 1) ? 1 : offset;   // 行号对外从 1 开始

    // 单遍扫描:只留住要返回的那几行,内存跟文件大小无关
    std::size_t total = 0;
    std::vector<std::string> picked;
    picked.reserve(limit < 256 ? limit : 256);

    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();   // 兼容 CRLF
        ++total;
        if (total >= first && picked.size() < limit) {
            picked.push_back(line);
        }
    }

    if (total > 0 && first > total) {
        return "错误:offset=" + std::to_string(offset) + " 超出范围(总行数 " +
               std::to_string(total) + ")";
    }

    const std::size_t width = std::to_string(total > 0 ? total : 1).size();

    std::string out = "文件: " + path + "\n总行数: " + std::to_string(total) + "\n";
    if (picked.empty()) {
        out += "本次: 没有内容(空文件或已到末尾)\n";
    } else {
        out += "本次: 第 " + std::to_string(first) + "-" +
               std::to_string(first + picked.size() - 1) + " 行,共 " +
               std::to_string(picked.size()) + " 行(行号从 1 开始)\n";
    }
    out += "\n";

    for (std::size_t i = 0; i < picked.size(); ++i) {
        out += pad_no(first + i, width);
        out += "| ";
        out += picked[i];
        out += '\n';
    }

    if (!picked.empty()) {
        const std::size_t last = first + picked.size() - 1;
        if (last < total) {
            out += "\n[后面还有 " + std::to_string(total - last) + " 行,用 offset=" +
                   std::to_string(last + 1) + " 继续读]\n";
        }
    }
    return out;
}

std::string IO::write_text(const std::string& path, const std::string& content, bool append) {
    if (path.empty()) return "错误:path 不能为空";

    // filesystem 的 path 构造在路径编码非法时会抛,统一兜住
    try {
        const fs::path p(path);
        if (p.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(p.parent_path(), ec);   // 已存在不算错
            if (ec) {
                return "错误:无法创建目录 " + p.parent_path().string() + ": " + ec.message();
            }
        }

        std::ofstream f(p, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
        if (!f) return "错误:无法写入文件: " + path;

        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!f) return "错误:写入失败: " + path;
    } catch (const std::exception& e) {
        return "错误:写文件失败: " + std::string(e.what());
    }

    return std::string(append ? "已追加 " : "已写入 ") + path + "(" +
           std::to_string(content.size()) + " 字节)";
}

std::string IO::replace_text(const std::string& path, const std::string& old_text,
                             const std::string& new_text, bool replace_all) {
    if (old_text.empty()) return "错误:old_text 不能为空";

    std::string data, err;
    if (!load_file(path, data, err)) return err;

    // 先数一遍匹配,决定能不能改
    std::size_t count = 0;
    for (std::size_t pos = data.find(old_text); pos != std::string::npos;
         pos = data.find(old_text, pos + old_text.size())) {
        ++count;
    }

    if (count == 0) {
        return "错误:在 " + path + " 里没有找到 old_text。先用 read_file 看清原文,"
               "注意缩进、空格、换行必须完全一致";
    }
    if (count > 1 && !replace_all) {
        return "错误:old_text 匹配到 " + std::to_string(count) +
               " 处,请给出更长更唯一的片段,或设 replace_all=true";
    }

    std::string out;
    out.reserve(data.size() + new_text.size() * count);

    std::size_t from = 0;
    std::size_t pos  = data.find(old_text);
    while (pos != std::string::npos) {
        out.append(data, from, pos - from);
        out += new_text;
        from = pos + old_text.size();
        if (!replace_all) break;
        pos = data.find(old_text, from);
    }
    out.append(data, from, data.size() - from);

    const std::string wret = write_text(path, out, /*append=*/false);
    if (wret.compare(0, 7, "错误:") == 0) return wret;

    return "已修改 " + path + ":替换 " + std::to_string(replace_all ? count : 1) + " 处";
}

// ---------- 工具入口 ----------

std::string IO::tool_read_file(const std::string& argument) {
    json j;
    if (!parse_args(argument, j)) return "错误:参数不是合法的 JSON 对象";

    std::string path;
    if (!need_str(j, "path", path) || path.empty()) return "错误:缺少字符串字段 path";

    std::size_t offset = 1;
    std::size_t limit  = 0;
    if (!opt_size(j, "offset", 1, offset)) return "错误:offset 必须是非负整数";
    if (!opt_size(j, "limit",  0, limit))  return "错误:limit 必须是非负整数";

    return read_text(path, offset, limit);
}

std::string IO::tool_write_file(const std::string& argument) {
    json j;
    if (!parse_args(argument, j)) return "错误:参数不是合法的 JSON 对象";

    std::string path, content;
    if (!need_str(j, "path", path) || path.empty()) return "错误:缺少字符串字段 path";
    if (!need_str(j, "content", content)) return "错误:缺少字符串字段 content";

    bool append = false;
    if (!opt_bool(j, "append", false, append)) return "错误:append 必须是布尔值";

    return write_text(path, content, append);
}

std::string IO::tool_edit_file(const std::string& argument) {
    json j;
    if (!parse_args(argument, j)) return "错误:参数不是合法的 JSON 对象";

    std::string path, old_text, new_text;
    if (!need_str(j, "path", path) || path.empty()) return "错误:缺少字符串字段 path";
    if (!need_str(j, "old_text", old_text)) return "错误:缺少字符串字段 old_text";
    if (!need_str(j, "new_text", new_text)) return "错误:缺少字符串字段 new_text";

    bool replace_all = false;
    if (!opt_bool(j, "replace_all", false, replace_all)) return "错误:replace_all 必须是布尔值";

    return replace_text(path, old_text, new_text, replace_all);
}
