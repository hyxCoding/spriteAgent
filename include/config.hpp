#pragma once
#include <json.hpp>
#include <string>

struct LLMConfig
{
    std::string base_url;
    std::string model;
    std::string api_key;
    std::string protocol;  // 协议名,"OpenAI" 等

    // ---------- 文生图 ----------
    // 响应里从哪个字段取图。只认这两个值,不做"来什么都试"的兜底:
    //   "base64" -> 取 data[].b64_json,由适配层解码
    //   "url"    -> 取 data[].url,由适配层下载成字节
    // 写错值会在发请求前直接报 Unsupported,不会静默按 base64 处理
    std::string image_gen_return_kind = "base64";
    // 输出格式固定 png:请求里恒发 output_format=png,落盘也只认 .png,不再可配

    bool stream = false;
    int context_length = 128 * 1024;
    float compaction_threshold = 0.9f;

    // ---------- 原样并进请求体的可选字段 ----------
    // temperature / max_tokens / top_p / top_k / enable_thinking / seed ……
    // 与代码自己生成的字段(model / messages / stream / tools / size …)重名时
    // 直接报错,不静默覆盖 —— 否则"我设的 model 怎么没生效"这类问题极难查
    nlohmann::json extra_body = nlohmann::json::object();
};
