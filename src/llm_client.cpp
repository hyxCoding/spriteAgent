#include "llm_client.hpp"
#include "httplib.h"
#include <iostream>
#include <json.hpp>

using nlohmann::json;

std::size_t calculate_tokens(std::size_t bytes) { // 粗算上下文token,兜底逻辑
    return static_cast<std::size_t>(bytes / 2.0);
}

std::optional<std::size_t> get_total_tokens(const nlohmann::json& resp) {
    if (!resp.is_object()) return std::nullopt;

    auto usage_it = resp.find("usage");
    if (usage_it == resp.end() || !usage_it->is_object()) return std::nullopt;

    auto total_it = usage_it->find("total_tokens");
    if (total_it == usage_it->end()) return std::nullopt;

    if (total_it->is_number_integer()) {
        return total_it->get<std::size_t>();
    }
    // 兼容某些返回把数字写成浮点的情况（如 21.0）
    if (total_it->is_number_float()) {
        return static_cast<std::size_t>(total_it->get<double>());
    }
    return std::nullopt;
}

std::optional<json> LLMClient::chat(const json& messages, const json& tools) {
    // 1. 组装标准请求体:{model, messages, stream, tools?}
    json req = {
        {"model", config.model},
        {"messages", messages},
        {"stream", false}          // 非流式,一次性返回
    };
    if (!tools.empty()) {
        req["tools"] = tools;      // 不传工具时干脆不要这个字段,别发空数组
    }

    httplib::SSLClient cli(config.host, config.port);
#ifdef SPRITEAGENT_CA_CERT_FILE
    cli.set_ca_cert_path(SPRITEAGENT_CA_CERT_FILE);
#endif
    cli.enable_server_certificate_verification(true);
    cli.set_connection_timeout(10, 0);   // 10s
    cli.set_read_timeout(120, 0);        // 大模型可能慢,读超时给长点

    httplib::Headers headers = {
        {"Authorization", "Bearer " + config.api_key},
        {"Content-Type",  "application/json"}
    };
    
    std::string req_stream = req.dump();

    auto res = cli.Post(config.path, headers, req_stream, "application/json");

    // 2. HTTP 层
    if (!res) {
        std::cerr << "[请求失败] " << httplib::to_string(res.error()) << "\n";
        return std::nullopt;
    }
    if (res->status != 200) {
        std::cerr << "[HTTP " << res->status << "] " << res->body << "\n";
        return std::nullopt;
    }

    // 3. 解析标准响应体:{"choices":[{"message":{...},"finish_reason":"..."}],...}
    auto resp = json::parse(res->body, nullptr, false);
    if (resp.is_discarded() || !resp.is_object()) {
        std::cerr << "[JSON 解析失败] " << res->body << "\n";
        return std::nullopt;
    }
    // 标准错误体:{"error":{"message":"...","type":"..."}}
    if (resp.contains("error")) {
        std::cerr << "[接口返回错误] " << resp["error"].dump() << "\n";
        return std::nullopt;
    }
    if (!resp.contains("choices") || !resp["choices"].is_array() || resp["choices"].empty()) {
        std::cerr << "[响应格式异常] " << res->body << "\n";
        return std::nullopt;
    }

    const auto& choice = resp["choices"][0];
    if (!choice.is_object() || !choice.contains("message") || !choice["message"].is_object()) {
        std::cerr << "[响应缺少 message] " << res->body << "\n";
        return std::nullopt;
    }

    size_t token;
    auto get_token = get_total_tokens(resp);
    if(get_token.has_value())
    {
        token = get_token.value();
    }

    else // 兜底，粗略估算
    {
        token = calculate_tokens(req_stream.size());
    }
    
    if(token > static_cast<std::size_t>(compaction_threshold * context_length))
    {
        needCompaction = true;
    }

    return choice["message"];
}
