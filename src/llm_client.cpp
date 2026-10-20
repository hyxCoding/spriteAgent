#include "llm_client.hpp"
#include "httplib.h"
#include "json.hpp"

using nlohmann::json;

std::string LLMClient::chat( const std::string& msg) {
    // 1. 构造请求 JSON
    json req = {
        {"model", config.model},
        {"messages", json::array({
            {{"role", "system"}, {"content", "你是一个简洁的助手，用中文回答。"}},
            {{"role", "user"},   {"content", msg}}
        })},
        {"stream", false}          // 非流式，一次性返回
    };

    httplib::SSLClient cli(config.host, config.port);
    cli.enable_server_certificate_verification(true);
    cli.set_connection_timeout(10, 0);   // 10s
    cli.set_read_timeout(120, 0);        // 大模型可能慢，读超时给长点

    httplib::Headers headers = {
        {"Authorization", "Bearer " + config.api_key},
        {"Content-Type",  "application/json"}
    };

    auto res = cli.Post(config.path, headers, req.dump(), "application/json");

    // 2. 处理结果
    if (!res) {
        std::cerr << "[请求失败] " << httplib::to_string(res.error()) << "\n";
        return "";
    }
    if (res->status != 200) {
        std::cerr << "[HTTP " << res->status << "] " << res->body << "\n";
        return "";
    }

    // 3. 解析响应 JSON
    try {
        json resp = json::parse(res->body);
        // 标准 OpenAI 格式：choices[0].message.content
        if (resp.contains("choices") && !resp["choices"].empty()) {
            return resp["choices"][0]["message"]["content"].get<std::string>();
        }
        std::cerr << "[响应格式异常] " << res->body << "\n";
    } catch (const json::exception& e) {
        std::cerr << "[JSON 解析失败] " << e.what() << "\n" << res->body << "\n";
    }
    return "";
}