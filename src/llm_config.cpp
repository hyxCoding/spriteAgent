#include "llm_config.hpp"

LLMConfig LLMConfig::from_json(const nlohmann::json& j)
{
    LLMConfig cfg;

    // 整份配置收进 extra_body,读一个摘一个,剩下的原样发出去。
    // 摘除跟读取写在同一个 lambda 里,以后加字段不会漏 —— 漏了就会重复出现在请求体里
    cfg.extra_body = j;
    const auto take = [&j, &cfg](const char* key, auto& field)
    {
        field = j.value(key, field);
        cfg.extra_body.erase(key);
    };

    // 尾部斜杠不在这里处理:拼 URL 是 Wire 的事,它每次都会去掉
    take("base_url", cfg.base_url);
    take("model", cfg.model);
    take("api_key", cfg.api_key);
    take("protocol", cfg.protocol);
    take("context_length", cfg.context_length);
    take("compaction_threshold", cfg.compaction_threshold);
    take("image_gen_return_kind", cfg.image_gen_return_kind);
    take("stream", cfg.stream);

    return cfg;
}
