#include "tools/image_tool.hpp"
#include "tools/io_tools.hpp"
#include "llm_client.hpp"
#include <json.hpp>
#include <cctype>
#include <cstdlib>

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

std::string ImageTool::recognize_image(const std::string& argument) {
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
    if (!j.contains("requirement") || !j["requirement"].is_string()) {
        return "错误:缺少字符串参数 requirement";
    }

    const std::string requirement = j["requirement"].get<std::string>();
    if (requirement.empty()) {
        return "错误:requirement 为空";
    }

    const std::string b64 = IO::read_image_base64(path);
    if (b64.empty()) {
        return "错误:无法读取文件 " + path;
    }

    const char* api_key = "sk-8ca0be6c3f6075716db5d256817a72111b89ce2cca4312fe";

    LLMClient vision_client;
    vision_client.config.api_key = api_key;
    vision_client.config.host = "tokendance.space";
    vision_client.config.model = "dots-3-note-preview";
    vision_client.config.path = "/gateway/v1/chat/completions";

    const std::string data_url = "data:" + mime_from_path(path) + ";base64," + b64;
    const json messages = json::array({
        {
            {"role", "user"},
            {"content", json::array({
                {
                    {"type", "text"},
                    {"text", requirement}
                },
                {
                    {"type", "image_url"},
                    {"image_url", {
                        {"url", data_url},
                        {"detail", "auto"}
                    }}
                }
            })}
        }
    });

    const auto reply = vision_client.chat(messages, json::array());
    if (!reply || !reply->contains("content")) {
        return "错误:图片识别请求失败或响应缺少 content";
    }

    const auto& content = (*reply)["content"];
    if (content.is_string()) {
        return content.get<std::string>();
    }
    if (content.is_array()) {
        std::string text;
        for (const auto& part : content) {
            if (part.is_object() && part.contains("text") && part["text"].is_string()) {
                if (!text.empty()) text += '\n';
                text += part["text"].get<std::string>();
            }
        }
        if (!text.empty()) return text;
    }

    return "错误:图片识别响应中没有可用文本";
}
