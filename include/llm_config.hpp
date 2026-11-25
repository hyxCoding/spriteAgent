#pragma once

#include <json.hpp>
#include <string>

struct LLMConfig
{
    std::string base_url;
    std::string model;
    std::string api_key;
    std::string protocol;  // "OpenAI" / "Anthropic" / "Gemini"

    // ---------- 文生图 ----------
    // 响应里从哪个字段取图,只认这两个值,写错会在发请求前报 Unsupported:
    //   "base64" -> data[].b64_json,由适配层解码
    //   "url"    -> data[].url,由适配层下载成字节
    std::string image_return = "base64";
    // 输出格式固定 png,请求里恒发 output_format=png,落盘也只认 .png

    bool stream = false;
    int context = 128 * 1024;    // 单位 token
    float compact_ratio = 0.9f;  // 上下文用到这个比例就压缩

    // ---------- 原样并进请求体的可选字段 ----------
    // temperature / max_tokens / top_p / seed …… 与代码自己生成的字段
    // (model / messages / stream / tools / size)重名时直接报错,不静默覆盖
    nlohmann::json extra_body = nlohmann::json::object();

    // 从配置文件里的一条读出来。缺省值以成员初始化为准,配置里写了的才覆盖
    static LLMConfig from_json(const nlohmann::json& j);
};
