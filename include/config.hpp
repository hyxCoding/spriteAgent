#pragma once
#include <optional>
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
    // 落盘格式,用服务端 output_format 的原生词汇:png / jpeg / webp。
    // 不填 = 请求里不发这个字段,由服务端决定格式;填了就必须与 out_path 的扩展名
    std::optional<std::string> image_gen_output_format;

    bool stream = false;
    int context_length = 128 * 1024;
    float compaction_threshold = 0.9f;
    std::optional<float> temperature;
    std::optional<int> max_tokens;  // 单次调用最大输出
};
