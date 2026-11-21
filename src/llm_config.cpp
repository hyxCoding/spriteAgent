#include "llm_config.hpp"

LLMConfig LLMConfig::from_json(const nlohmann::json& j)
{
    LLMConfig cfg;

    // 整份配置收进 extra_body,再摘掉显式消费的字段,剩下的原样发出去
    cfg.extra_body = j;
    for (const char* key : consumed_keys())
        cfg.extra_body.erase(key);

    cfg.context_length = j.value("context_length", cfg.context_length);
    cfg.compaction_threshold = j.value("compaction_threshold", cfg.compaction_threshold);
    cfg.protocol = j.value("protocol", cfg.protocol);
    cfg.image_gen_return_kind = j.value("image_gen_return_kind", cfg.image_gen_return_kind);
    cfg.stream = j.value("stream", cfg.stream);
    // 尾部斜杠不在这里处理:拼 URL 是 Wire 的事,它每次都会去掉
    cfg.base_url = j.value("base_url", cfg.base_url);
    cfg.model = j.value("model", cfg.model);
    cfg.api_key = j.value("api_key", cfg.api_key);

    return cfg;
}
