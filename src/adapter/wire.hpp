#pragma once

#include <json_fwd.hpp>
#include <string>
#include <utility>
#include <vector>

#include "adapter/llm_types.hpp"
#include "config.hpp"

// 【内部头】传输层：把"发一次 HTTP、判状态码、解析 JSON、探错误体、打诊断日志"这套
// 与协议无关的动作收在一处。协议实现只负责拼 body、解 body，不重复写这些。
//
// 跟 codec.hpp 一样故意放在 src/ 下：src 是 PRIVATE include 目录，库外 include 不到。
// 外部要发请求只能走 IChat / IImageGen，传输细节出不了 adapter。
namespace adapter
{

// 协议族的差异压缩成数据。加一个协议时多数情况只改这里几个字段，
// 不用把发请求的代码再抄一遍
struct WireInfo
{
    std::string chat_suffix = "/chat/completions";
    std::string image_suffix = "/images/generations";

    // 鉴权头的名字和前缀。OpenAI 是 "Authorization: Bearer xxx"，
    // Anthropic 是 "x-api-key: xxx"(无前缀)
    std::string auth_header = "Authorization";
    std::string auth_prefix = "Bearer ";

    // 协议要求但不能从 LLMConfig 推出来的头，比如 anthropic-version
    std::vector<std::pair<std::string, std::string>> extra_headers;

    // 错误体的点号路径，如 "error.message"；空表示不探
    std::string error_path = "error.message";

    long read_timeout_sec = 210;
};

class Wire
{
   public:
    Wire(LLMConfig cfg, WireInfo info);

    // 一次做完：拼 URL、加鉴权、发请求、诊断日志、状态码分类、JSON 解析、错误体探测。
    // 失败时 detail 里带原始响应体(截断过)，调用方可以直接展示给模型看
    Result<nlohmann::json> post_json(const std::string& suffix, const nlohmann::json& body) const;

    // 下载一个远程资源，二进制原样返回，不做 JSON 解析。
    // 图片生成接口返回 URL 时（dall-e-3 的默认形态）用它把图取回来。
    // 故意不带鉴权头：这类地址通常在第三方 CDN 上，把 api_key 发过去等于泄漏；
    // 相对路径（以 / 开头）会接到 base_url 后面。有字节上限，超了直接失败
    Result<std::string> get_bytes(const std::string& url) const;

    const LLMConfig& cfg() const
    {
        return m_cfg;
    }
    const WireInfo& info() const
    {
        return m_info;
    }

   private:
    LLMConfig m_cfg;
    WireInfo m_info;
};

}  // namespace adapter
