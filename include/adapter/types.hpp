#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "message/msg_base.hpp"

// 适配层对外的领域类型。这里只放"要做什么事"的数据，
namespace adapter
{

// 协议族。新增一个协议时在这里加一项，再到 factory.cpp 补一个 case
enum class Protocol
{
    OpenAI,
    Anthropic,
    Gemini,
};

// 失败分类。调用方需要区分"网络挂了"和"key 错了"
enum class Err
{
    Ok,
    Transport,    // 连不上 / 超时 / TLS 握手失败
    Auth,         // 401 403，key 或权限问题
    RateLimit,    // 429，可以退避后重试
    Server,       // 5xx，服务端问题，可以重试
    BadResponse,  // 不是 JSON、缺字段、200 里带 error 体
    Unsupported,  // 当前协议没有这个能力
};

// 统一返回包。项目里不抛异常，所有失败都走这里。
template <typename T>
struct Result
{
    Err err = Err::Ok;
    std::string detail;  // 给人看的一句话，直接进 tool result 或日志
    T value{};

    explicit operator bool() const
    {
        return err == Err::Ok;
    }
};

// 造一个失败结果，省得每处都写三行
template <typename T>
Result<T> make_error(Err e, std::string detail)
{
    Result<T> r;
    r.err = e;
    r.detail = std::move(detail);
    return r;
}

// token 用量。各协议字段名不同，由各自的 codec 填成这个统一形状；
// 拿不到时 valid=false，由上层决定要不要按字符数粗估兜底
struct Usage
{
    std::size_t input = 0;
    std::size_t output = 0;
    std::size_t total = 0;
    bool valid = false;
};

// 工具声明。parameters 是 JSON Schema 原文(字符串)，与协议无关；
// 各协议自己包成 {type:"function",...} / {name,input_schema} / functionDeclarations。
// Tools::get_tool_info() 返回的就是这个类型的数组(tools.hpp 里以 ToolInfo 别名对外)，
// Agent 原样交给 ChatRequest::tools，中间不做任何转换
struct ToolSpec
{
    std::string name;
    std::string description;
    std::string parameters;
};

// ---------- 文本对话 ----------
// messages 指向上层的上下文，不拷贝
struct ChatRequest
{
    const std::vector<msg::Message>* messages = nullptr;
    const std::vector<ToolSpec>* tools = nullptr;

    // 请求级覆盖。不填就用 LLMConfig 里的默认值；两边都没有就不发这个字段，
    std::optional<float> temperature;
    std::optional<int> max_tokens;
};

struct ChatResponse
{
    msg::Message message;  // 已归一化成内部类型，纯文本 + tool_calls
    Usage usage;
    std::string finish_reason;  // 各协议原样透传，不翻译成枚举
};

// ---------- 单轮多模态（图片理解） ----------
// 只在工具里用一次：一张图 + 一句要求 -> 一段文字。用完即弃，不产生上下文消息，
// 图片数据也不进历史 —— 历史里最多留一个路径字符串。
// 这样上下文体积只跟文字量有关，换协议换模型都不用重新编码历史。
struct VisionRequest
{
    std::string prompt;     // 要看什么
    std::string image_url;  // data:URL（本地文件）或 http(s) 地址（远程图片）
    std::string detail;     // "auto" / "low" / "high"；空表示不发这个字段
    std::optional<float> temperature;
    std::optional<int> max_tokens;
};

// ---------- 图片生成 ----------
// 图生图的输入图。
struct ImageInput
{
    std::string data;  // 文件原始字节，不解码
    std::string mime;  // image/png / image/jpeg / image/webp
};

// 响应里取哪个字段(base64 内联 / 远程 url)由 LLMConfig::image_gen_return_kind
// 显式决定，适配层负责把 url 下载成字节。所以这里没有"这是哪种形态"的枚举 ——
// 上层拿到的永远是一份能直接落盘的字节，不用关心协议差异。
// 输出格式也固定是 png，由适配层写进请求体，所以这里同样没有格式字段
struct ImageGenRequest
{
    std::string prompt;
    int n = 1;
    std::string size;        // "1024x1024"，空表示用服务端默认
    std::string background;  // "transparent" 之类，空表示不发
    // 空 = 文生图；非空 = 图生图，按顺序作为参考图
    std::vector<ImageInput> images;
};

struct ImageGenResponse
{
    std::vector<std::string> images;  // 每张图的原始字节，已解码、已下载
    Usage usage;
};

}  // namespace adapter
