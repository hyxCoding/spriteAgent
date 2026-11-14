#pragma once

#include <json.hpp>
#include <string>
#include <vector>

#include "common/result.hpp"
#include "common/tool_spec.hpp"
#include "message/msg_base.hpp"

// 适配层的领域类型:只放"要发什么请求、拿回什么结果"的数据。
namespace adapter
{

// 协议族。新增一个协议时在这里加一项，再到 factory.cpp 补一个 case
enum class Protocol
{
    OpenAI,
    Anthropic,
    Gemini,
};

// token 用量。各协议字段名不同，由各自的 codec 填成这个统一形状；
// 拿不到时 valid=false，由上层决定要不要按字符数粗估兜底
struct Usage
{
    std::size_t input = 0;
    std::size_t output = 0;
    std::size_t total = 0;
    bool valid = false;
};

// ---------- 文本对话 ----------
// messages 指向上层的上下文，不拷贝
struct ChatRequest
{
    const std::vector<msg::Message>* messages = nullptr;
    // 工具声明是 common 里的 ToolSpec,适配层只负责包成各协议的形状,
    // 不拥有也不生产它
    const std::vector<ToolSpec>* tools = nullptr;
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
