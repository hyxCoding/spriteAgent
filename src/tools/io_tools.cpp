#include "tools/io_tools.hpp"

#include <openssl/evp.h>

#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <json.hpp>
#include <string>
#include <system_error>
#include <vector>

#include "encoding.hpp"

using nlohmann::json;
namespace fs = std::filesystem;

namespace
{

// 文本文件上限:再大就不读了,免得一次扫几百 MB
constexpr std::uintmax_t kMaxBytes = 512ull * 1024 * 1024;
constexpr std::size_t kDefaultLines = 2000;  // read_file 默认返回行数
constexpr std::size_t kMaxLines = 5000;      // read_file 单次返回行数上限
constexpr std::size_t kMaxOutputBytes =
    32 * 1024;  // read_file 单次返回内容上限,和 shell 的 max_output 对齐

// 中文路径和 UTF-8 处理统一走 encoding,别让 filesystem 按 ANSI 解释
using encoding::clip_utf8;
using encoding::path_to_utf8;
using encoding::to_path;

// 取文件大小(打不开返回 -1)
std::streamoff file_size(const std::string& path)
{
    std::ifstream f(to_path(path), std::ios::binary | std::ios::ate);
    if (!f)
        return -1;
    return f.tellg();
}

// 读整个文件(二进制,原样保留换行)。失败返回 false 并填 err
bool load_file(const std::string& path, std::string& out, std::string& err)
{
    const std::streamoff size = file_size(path);
    if (size < 0)
    {
        err = "错误:无法打开文件: " + path;
        return false;
    }
    if (static_cast<std::uintmax_t>(size) > kMaxBytes)
    {
        err = "错误:文件太大(" + std::to_string(size) + " 字节),超过 " + std::to_string(kMaxBytes)
              + " 字节上限";
        return false;
    }

    std::ifstream f(to_path(path), std::ios::binary);
    if (!f)
    {
        err = "错误:无法打开文件: " + path;
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// 行号右对齐,读出来的内容更容易按行对照
std::string pad_no(std::size_t n, std::size_t width)
{
    std::string s = std::to_string(n);
    if (s.size() < width)
    {
        s.insert(0, width - s.size(), ' ');
    }
    return s;
}

// ---------- 工具参数小工具 ----------

bool parse_args(const std::string& argument, json& j)
{
    j = json::parse(argument, nullptr, false);
    return !j.is_discarded() && j.is_object();
}

// 必填字符串(允许空串)
bool need_str(const json& j, const char* key, std::string& out)
{
    auto it = j.find(key);
    if (it == j.end() || !it->is_string())
        return false;
    out = it->get<std::string>();
    return true;
}

// 可选非负整数,缺省用 def;给了但不是非负整数返回 false
bool opt_size(const json& j, const char* key, std::size_t def, std::size_t& out)
{
    auto it = j.find(key);
    if (it == j.end() || it->is_null())
    {
        out = def;
        return true;
    }
    if (it->is_number_unsigned())
    {  // 先判无符号,避免 get<long long> 溢出抛异常
        out = static_cast<std::size_t>(it->get<unsigned long long>());
        return true;
    }
    if (it->is_number_integer())
    {
        const long long v = it->get<long long>();
        if (v < 0)
            return false;
        out = static_cast<std::size_t>(v);
        return true;
    }
    return false;
}

bool opt_bool(const json& j, const char* key, bool def, bool& out)
{
    auto it = j.find(key);
    if (it == j.end() || it->is_null())
    {
        out = def;
        return true;
    }
    if (!it->is_boolean())
        return false;
    out = it->get<bool>();
    return true;
}

// 按文件自己的换行风格归一化片段:CRLF 文件里 \n 补成 \r\n,LF 文件里 \r\n 压成 \n。
// read_file 显示时会把行尾 \r 剥掉,模型给的多行片段只有 \n,
// 不归一化的话,CRLF 文件上的跨行替换永远匹配不到。
std::string normalize_eol(const std::string& s, bool crlf)
{
    std::string out;
    out.reserve(s.size() + (crlf ? s.size() / 8 : 0));
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        const char c = s[i];
        if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n')
            continue;  // 先统一成 \n
        if (c == '\n' && crlf)
            out += '\r';
        out += c;
    }
    return out;
}

// 探测目标文件是不是 UTF-8:看开头 64KB 就够了。文件不存在(新文件)按 UTF-8
bool file_is_utf8(const std::string& path)
{
    std::ifstream f(to_path(path), std::ios::binary);
    if (!f)
        return true;

    char buf[64 * 1024];
    f.read(buf, static_cast<std::streamsize>(sizeof(buf)));
    const auto n = static_cast<std::size_t>(f.gcount());
    if (n == 0)
        return true;

    std::string head(buf, n);
    if (n == sizeof(buf))
    {
        // 缓冲区末尾可能切在多字节字符中间,先退到上一个完整字符的边界再判断
        std::size_t cut = n;
        while (cut > 0 && (static_cast<unsigned char>(head[cut - 1]) & 0xC0) == 0x80)
            --cut;
        if (cut > 0)
            --cut;
        head.resize(cut);
    }
    return encoding::is_valid_utf8(head);
}

// 探测目标文件现有的换行风格:看开头 64KB 就够了。文件不存在(新文件)按 LF
bool file_is_crlf(const std::string& path)
{
    std::ifstream f(to_path(path), std::ios::binary);
    if (!f)
        return false;

    char buf[64 * 1024];
    f.read(buf, static_cast<std::streamsize>(sizeof(buf)));
    const auto n = static_cast<std::size_t>(f.gcount());
    for (std::size_t i = 0; i + 1 < n; ++i)
    {
        if (buf[i] == '\r' && buf[i + 1] == '\n')
            return true;
    }
    return false;
}

// 取 s 里第 from..to 行(行号从 1 开始)。故意不加 "行号| " 前缀:
// 回显给模型看的内容,它可以直接拿去当下一次的 old_text
std::string line_window(const std::string& s, std::size_t from, std::size_t to)
{
    std::string r;
    std::size_t no = 0;
    std::size_t begin = 0;
    while (begin < s.size() && no < to)
    {
        const auto nl = s.find('\n', begin);
        const std::size_t end = (nl == std::string::npos) ? s.size() : nl;
        ++no;
        if (no >= from)
        {
            std::size_t len = end - begin;
            if (len > 0 && s[begin + len - 1] == '\r')
                --len;  // 显示时别带 CRLF 的 \r
            r.append(s, begin, len);
            r += '\n';
        }
        if (nl == std::string::npos)
            break;
        begin = nl + 1;
    }
    return r;
}

}  // namespace

std::string IO::read_image_base64(const std::string& path)
{
    std::ifstream f(to_path(path), std::ios::binary | std::ios::ate);
    if (!f)
        return "";

    std::streamsize size = f.tellg();
    if (size <= 0)
        return "";  // 空文件或取大小失败
    f.seekg(0, std::ios::beg);

    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!f.read(reinterpret_cast<char*>(data.data()), size))
    {
        return "";
    }

    size_t out_len = 4 * ((data.size() + 2) / 3);
    std::string out(out_len, '\0');

    int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(out.data()), data.data(), static_cast<int>(data.size()));

    if (written < 0)
        return "";
    out.resize(static_cast<size_t>(written));
    return out;
}

std::string IO::read_text(const std::string& path, std::size_t offset, std::size_t limit)
{
    const std::streamoff size = file_size(path);
    if (size < 0)
        return "错误:无法打开文件: " + path;
    if (static_cast<std::uintmax_t>(size) > kMaxBytes)
    {
        return "错误:文件太大(" + std::to_string(size) + " 字节),超过 " + std::to_string(kMaxBytes)
               + " 字节上限";
    }

    std::ifstream f(to_path(path), std::ios::binary);
    if (!f)
        return "错误:无法打开文件: " + path;

    if (limit == 0)
        limit = kDefaultLines;
    if (limit > kMaxLines)
        limit = kMaxLines;

    const std::size_t first = (offset < 1) ? 1 : offset;  // 行号对外从 1 开始

    // 单遍扫描:只留住要返回的那几行,内存跟文件大小无关
    std::size_t total = 0;
    std::size_t bytes = 0;     // 已收内容的字节数
    bool size_capped = false;  // 是否被单次返回上限截断
    std::vector<std::string> picked;
    picked.reserve(limit < 256 ? limit : 256);

    std::string line;
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();  // 兼容 CRLF
        ++total;
        // 已经截断、还没到起点、或者行数够了,后面只数行数不再收内容
        if (size_capped || total < first || picked.size() >= limit)
            continue;

        // 文件可能是 GBK(记事本 ANSI 编码存的),逐行归一成 UTF-8 再给模型,
        // 否则非法字节会一路带到 json::dump() 里抛异常
        line = encoding::to_utf8(line);

        if (bytes + line.size() + 1 > kMaxOutputBytes)
        {
            if (picked.empty())
            {  // 单行就撑爆预算,截断它,否则一行都返回不了
                line = clip_utf8(line, kMaxOutputBytes);
                line += "...[本行超长,已截断]";
                picked.push_back(line);
            }
            size_capped = true;
            continue;
        }
        bytes += line.size() + 1;
        picked.push_back(line);
    }

    if (total > 0 && first > total)
    {
        return "错误:offset=" + std::to_string(offset) + " 超出范围(总行数 " + std::to_string(total)
               + ")";
    }

    const std::size_t width = std::to_string(total > 0 ? total : 1).size();

    std::string out = "文件: " + path + "\n总行数: " + std::to_string(total) + "\n";
    if (picked.empty())
    {
        out += "本次: 没有内容(空文件或已到末尾)\n";
    }
    else
    {
        out += "本次: 第 " + std::to_string(first) + "-" + std::to_string(first + picked.size() - 1)
               + " 行,共 " + std::to_string(picked.size()) + " 行(行号从 1 开始)";
        if (size_capped)
        {
            out += ",已达单次 " + std::to_string(kMaxOutputBytes) + " 字节上限";
        }
        out += "\n";
    }
    out +=
        "说明: 行号前缀 \"NNN| \" 和以上头部都只是定位信息,不属于文件内容;"
        "edit_file 的 old_text 不要包含它们\n\n";

    for (std::size_t i = 0; i < picked.size(); ++i)
    {
        out += pad_no(first + i, width);
        out += "| ";
        out += picked[i];
        out += '\n';
    }

    if (!picked.empty())
    {
        const std::size_t last = first + picked.size() - 1;
        if (last < total)
        {
            out += "\n[后面还有 " + std::to_string(total - last)
                   + " 行,用 offset=" + std::to_string(last + 1) + " 继续读]\n";
        }
    }
    return out;
}

std::string IO::write_text(const std::string& path, const std::string& content, bool append)
{
    if (path.empty())
        return "错误:path 不能为空";

    // 统一换行:跟随目标文件已有的风格,新文件用 LF。
    // 模型给的永远是 LF,不转换的话重写 CRLF 文件会把整个文件的换行都改掉
    std::string body = normalize_eol(content, file_is_crlf(path));

    // 追加到已有的 GBK 文件时按文件原编码写,否则同一个文件里会混进两种编码
    if (append && !body.empty() && !file_is_utf8(path))
    {
        body = encoding::from_utf8(body);
    }

    // filesystem 的 path 构造在路径编码非法时会抛,统一兜住
    try
    {
        const fs::path p = to_path(path);
        if (p.has_parent_path())
        {
            std::error_code ec;
            fs::create_directories(p.parent_path(), ec);  // 已存在不算错
            if (ec)
            {
                return "错误:无法创建目录 " + path_to_utf8(p.parent_path()) + ": " + ec.message();
            }
        }

        std::ofstream f(p, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
        if (!f)
            return "错误:无法写入文件: " + path;

        f.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!f)
            return "错误:写入失败: " + path;
    }
    catch (const std::exception& e)
    {
        return "错误:写文件失败: " + std::string(e.what());
    }

    return std::string(append ? "已追加 " : "已写入 ") + path + "(" + std::to_string(body.size())
           + " 字节)";
}

std::string IO::replace_text(const std::string& path,
                             const std::string& old_text,
                             const std::string& new_text,
                             bool replace_all)
{
    if (old_text.empty())
        return "错误:old_text 不能为空";

    std::string data, err;
    if (!load_file(path, data, err))
        return err;

    // 文件可能是 GBK(记事本 ANSI 编码存的)。模型给的是 UTF-8,先转成文件自己的编码再匹配,
    // old_text 才找得到;替换完写回去还是原编码,不会把整个文件悄悄改成 UTF-8
    const bool file_utf8 = encoding::is_valid_utf8(data);
    const std::string old_bytes = file_utf8 ? old_text : encoding::from_utf8(old_text);
    const std::string new_bytes = file_utf8 ? new_text : encoding::from_utf8(new_text);

    // 文件是 CRLF 还是 LF。read_file 显示时剥掉了行尾 \r,模型给的多行片段只有 \n,
    // 所以两边都按文件自己的风格归一化,否则跨行替换永远找不到
    const bool crlf = data.find("\r\n") != std::string::npos;
    const std::string needle = normalize_eol(old_bytes, crlf);
    const std::string repl = normalize_eol(new_bytes, crlf);

    // 先数一遍匹配,决定能不能改
    std::size_t count = 0;
    for (std::size_t pos = data.find(needle); pos != std::string::npos;
         pos = data.find(needle, pos + needle.size()))
    {
        ++count;
    }

    if (count == 0)
    {
        return "错误:在 " + path + " 里没有找到 old_text。先用 read_file 核对原文:"
               "注意缩进用的是空格还是 tab、行尾有没有多余空格,"
               "也不要把行号前缀 \"NNN| \" 或文件头的元信息复制进来";
    }
    if (count > 1 && !replace_all)
    {
        return "错误:old_text 匹配到 " + std::to_string(count)
               + " 处,请给出更长更唯一的片段,或设 replace_all=true";
    }

    const std::size_t kMaxEcho = 3;  // 最多回显几处,replace_all 时不至于刷屏

    std::string out;
    out.reserve(data.size() + repl.size() * count);

    std::vector<std::size_t> hits;  // 每处替换在 out 里的起始偏移,用来回显
    hits.reserve(kMaxEcho);

    std::size_t from = 0;
    std::size_t pos = data.find(needle);
    while (pos != std::string::npos)
    {
        out.append(data, from, pos - from);
        if (hits.size() < kMaxEcho)
            hits.push_back(out.size());
        out += repl;
        from = pos + needle.size();
        if (!replace_all)
            break;
        pos = data.find(needle, from);
    }
    out.append(data, from, data.size() - from);

    const std::string wret = write_text(path, out, /*append=*/false);
    if (wret.compare(0, 7, "错误:") == 0)
        return wret;

    if (out.empty())
    {
        return "已修改 " + path + ":替换 " + std::to_string(replace_all ? count : 1)
               + " 处,文件现在是空的";
    }

    // 回显改动区域:模型看不到自己实际写进去的内容,括号被吃掉、行重复都发现不了
    const std::size_t replaced = replace_all ? count : 1;
    const std::size_t kCtx = 2;  // 改动处前后各带几行

    // 替换后的内容占几行,用来算回显区间的末尾
    std::size_t repl_lines = 0;
    for (const char c : repl)
    {
        if (c == '\n')
            ++repl_lines;
    }
    if (!repl.empty() && repl.back() != '\n')
        ++repl_lines;

    std::string echo;
    std::size_t line_no = 1;
    std::size_t scanned = 0;
    for (std::size_t i = 0; i < hits.size(); ++i)
    {
        for (; scanned < hits[i]; ++scanned)
        {
            if (out[scanned] == '\n')
                ++line_no;
        }
        const std::size_t begin = line_no > kCtx ? line_no - kCtx : 1;
        const std::size_t end = line_no + (repl_lines > 0 ? repl_lines - 1 : 0) + kCtx;
        echo += "--- 第 " + std::to_string(begin) + "-" + std::to_string(end) + " 行 ---\n";
        echo += encoding::to_utf8(line_window(out, begin, end));
    }
    if (replaced > hits.size())
    {
        echo += "--- 另有 " + std::to_string(replaced - hits.size()) + " 处改动未显示 ---\n";
    }

    return "已修改 " + path + ":替换 " + std::to_string(replaced) + " 处,以下是改动后的实际内容:\n"
           + echo;
}

// ---------- 工具入口 ----------

std::string IO::tool_read_file(const std::string& argument)
{
    json j;
    if (!parse_args(argument, j))
        return "错误:参数不是合法的 JSON 对象";

    std::string path;
    if (!need_str(j, "path", path) || path.empty())
        return "错误:缺少字符串字段 path";

    std::size_t offset = 1;
    std::size_t limit = 0;
    if (!opt_size(j, "offset", 1, offset))
        return "错误:offset 必须是非负整数";
    if (!opt_size(j, "limit", 0, limit))
        return "错误:limit 必须是非负整数";

    return read_text(path, offset, limit);
}

std::string IO::tool_write_file(const std::string& argument)
{
    json j;
    if (!parse_args(argument, j))
        return "错误:参数不是合法的 JSON 对象";

    std::string path, content;
    if (!need_str(j, "path", path) || path.empty())
        return "错误:缺少字符串字段 path";
    if (!need_str(j, "content", content))
        return "错误:缺少字符串字段 content";

    bool append = false;
    if (!opt_bool(j, "append", false, append))
        return "错误:append 必须是布尔值";

    return write_text(path, content, append);
}

std::string IO::tool_edit_file(const std::string& argument)
{
    json j;
    if (!parse_args(argument, j))
        return "错误:参数不是合法的 JSON 对象";

    std::string path, old_text, new_text;
    if (!need_str(j, "path", path) || path.empty())
        return "错误:缺少字符串字段 path";
    if (!need_str(j, "old_text", old_text))
        return "错误:缺少字符串字段 old_text";
    if (!need_str(j, "new_text", new_text))
        return "错误:缺少字符串字段 new_text";

    bool replace_all = false;
    if (!opt_bool(j, "replace_all", false, replace_all))
        return "错误:replace_all 必须是布尔值";

    return replace_text(path, old_text, new_text, replace_all);
}
