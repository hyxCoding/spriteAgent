#pragma once

#include <functional>
#include <json_fwd.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "adapter/llm_types.hpp"
#include "common/http_client.hpp"
#include "common/result.hpp"
#include "llm_config.hpp"

// 【内部头】传输层：发 HTTP、判状态码、解析 JSON、探错误体、打日志这套与协议无关的动作。
// 协议实现只负责拼 / 解 body。放在 src/ 下，库外 include 不到。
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

    // 读超时(秒)。curl 的语义是"连续这么多秒平均速度低于 1 B/s 就判超时",
    // 不是整个请求的硬上限。
    // 非流式要等服务端全部生成完才开始回数据,首字节可能很晚
    long read_timeout_sec = 210;
    // 流式正常每秒都有 chunk,但首 token 之前可能有一段思考期,不能设太短
    long stream_read_timeout_sec = 20;
};

class Wire
{
   public:
    Wire(LLMConfig cfg, WireInfo info);

    // 一次做完：拼 URL、加鉴权、发请求、诊断日志、状态码分类、JSON 解析、错误体探测。
    // 失败时 detail 里带原始响应体(截断过)，调用方可以直接展示给模型看
    Result<nlohmann::json> post_json(const std::string& suffix, const nlohmann::json& body) const;

    // 流式 POST：每收到一段字节就回调，不在传输层攒完整响应。
    // 状态码非 200 时错误体不是 SSE，按普通请求报错，不喂给流解析器
    Result<bool> post_stream(const std::string& suffix,
                             const nlohmann::json& body,
                             const std::function<void(std::string_view)>& on_chunk) const;

    // 下载远程资源，二进制原样返回。生图接口返回 URL 时用它把图取回来。
    // 不带鉴权头(地址通常在第三方 CDN 上)；以 / 开头的相对路径接到 base_url 后面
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
    // 合并 extra_body、拼 URL、加鉴权、序列化。两个入口共用，免得漏字段。
    // 读超时由调用方给:流式和非流式差一个数量级
    Result<http::Request> build_request(const std::string& suffix,
                                        const nlohmann::json& body,
                                        long read_timeout_sec) const;

    LLMConfig m_cfg;
    WireInfo m_info;
};

}  // namespace adapter
