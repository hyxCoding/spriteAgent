#include "tools/image_tool.hpp"
#include "tools/io_tools.hpp"
#include <json.hpp>
#include <cctype>

using json = nlohmann::json;

namespace {

// 按扩展名猜 mime,猜不到就当二进制流
std::string mime_from_path(const std::string& path) {
    auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return "application/octet-stream";

    std::string ext;
    for (size_t i = dot + 1; i < path.size(); ++i) {
        ext += static_cast<char>(std::tolower(static_cast<unsigned char>(path[i])));
    }

    if (ext == "png")                   return "image/png";
    if (ext == "jpg" || ext == "jpeg")  return "image/jpeg";
    if (ext == "gif")                   return "image/gif";
    if (ext == "webp")                  return "image/webp";
    if (ext == "bmp")                   return "image/bmp";
    return "application/octet-stream";
}

} // namespace

std::string ImageTool::read_image_data_url(const std::string& argument) {
    auto j = json::parse(argument, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        return "错误:参数不是合法的 JSON 对象";
    }
    if (!j.contains("path") || !j["path"].is_string()) {
        return "错误:缺少字符串参数 path";
    }

    const std::string path = j["path"].get<std::string>();
    if (path.empty()) {
        return "错误:path 为空";
    }

    // 读文件 + base64 都交给 IO 层,这里只负责参数解析和 data URL 前缀
    const std::string b64 = IO::read_image_base64(path);
    if (b64.empty()) {
        return "错误:无法读取文件 " + path;
    }

    return "data:" + mime_from_path(path) + ";base64," + b64;
}
