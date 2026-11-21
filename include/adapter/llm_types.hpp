#pragma once

#include <functional>
#include <string>
#include <vector>

#include "common/tool_spec.hpp"
#include "message/msg_base.hpp"

// 适配层的领域类型:只放"要发什么请求、拿回什么结果"的数据
namespace adapter
{

// 协议族。新增协议时在这里加一项,再到 factory.cpp 补一个 case
enum class Protocol
{
    OpenAI,
    Anthropic,
    Gemini,
};

// token 用量。各协议字段名不同,由 codec 填成这个统一形状;
// 拿不到时 valid=false,上层自己决定要不要按字符数粗估
struct Usage
{
    std::size_t input = 0;
    std::size_t output = 0;
    std::size_t total = 0;
    bool valid = false;
};

// ---------- 文本对话 ----------

// messages 指向上层的上下文,不拷贝
struct ChatRequest
{
    const std::vector<msg::Message>* messages = nullptr;
    // 工具声明是 common 里的 ToolSpec,适配层只负责包成各协议形状
    const std::vector<ToolSpec>* tools = nullptr;

    // 非空 = 请求流式:思考过程(reasoning_content)边生成边回调。
    // 正文不回调,仍然攒完随 ChatResponse 返回
    std::function<void(const std::string&)> on_reasoning;
};

struct ChatResponse
{
    msg::Message message;  // 已归一化成内部类型,纯文本 + tool_calls
    Usage usage;
    std::string finish_reason;  // 各协议原样透传,不翻译成枚举
};

// ---------- 单轮多模态(图片理解) ----------
// 一次请求一张图 + 一句要求 -> 一段文字,用完即弃:不产生上下文消息,
// 图片数据也不进历史,历史里最多留一个路径字符串。
struct VisionRequest
{
    std::string prompt;     // 要看什么
    std::string image_url;  // data:URL(本地文件)或 http(s) 地址
    std::string detail;     // "auto" / "low" / "high";空表示不发这个字段
};

// ---------- 图片生成 ----------

// 图生图的输入图
struct ImageInput
{
    std::string data;  // 文件原始字节,不解码
    std::string mime;  // image/png / image/jpeg / image/webp
};

// 响应取 base64 还是远程 url 由 LLMConfig::image_gen_return_kind 决定,
// 适配层负责解码 / 下载,上层拿到的永远是能直接落盘的字节。
// 输出格式固定 png,由适配层写进请求体,所以这里没有格式字段
struct ImageGenRequest
{
    std::string prompt;
    std::string size;        // "1024x1024",空表示用服务端默认
    std::string background;  // "transparent" 之类,空表示不发
    // 空 = 文生图;非空 = 图生图,按顺序作为参考图
    std::vector<ImageInput> images;
};

struct ImageGenResponse
{
    std::vector<std::string> images;  // 每张图的原始字节,已解码、已下载
    Usage usage;
};

}  // namespace adapter
