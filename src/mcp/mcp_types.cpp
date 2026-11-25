#include "mcp/mcp_types.hpp"

#include <utility>

#include "common/json_util.hpp"

namespace mcp
{

bool ServerConfig::from_json(const std::string& name,
                             const nlohmann::json& j,
                             ServerConfig& out,
                             std::string& reason)
{
    reason.clear();

    if (!j.is_object())
    {
        reason = "配置不是 JSON 对象";
        return false;
    }

    ServerConfig cfg;
    cfg.name = name;

    // 配置是手写的,类型写错不能让它抛出去 —— 一律用不抛的取值工具
    std::string type = "http";
    json_util::get_str_opt(j, "type", type);

    if (type == "http")
        cfg.kind = TransportKind::Http;
    else if (type == "stdio")
        cfg.kind = TransportKind::Stdio;
    else
    {
        reason = "未知的 type " + type;
        return false;
    }

    json_util::get_str_opt(j, "url", cfg.url);
    json_util::get_bool_opt(j, "enabled", true, cfg.enabled);
    json_util::get_int_opt(j, "timeout_ms", cfg.timeout_ms);
    if (cfg.timeout_ms <= 0)
        cfg.timeout_ms = 60000;

    if (j.contains("headers") && j["headers"].is_object())
    {
        for (const auto& h : j["headers"].items())
        {
            if (h.value().is_string())
                cfg.headers.emplace_back(h.key(), h.value().get<std::string>());
        }
    }

    // stdio 的字段先读进来。等 transport_stdio 接上时,配置格式不用再动
    json_util::get_str_opt(j, "command", cfg.command);
    if (j.contains("args") && j["args"].is_array())
    {
        for (const auto& a : j["args"])
        {
            if (a.is_string())
                cfg.args.push_back(a.get<std::string>());
        }
    }
    if (j.contains("env") && j["env"].is_object())
    {
        for (const auto& e : j["env"].items())
        {
            if (e.value().is_string())
                cfg.env.emplace_back(e.key(), e.value().get<std::string>());
        }
    }

    if (cfg.kind == TransportKind::Stdio)
    {
        reason = "本期只支持 http 传输,stdio 配置已跳过";
        return false;
    }
    if (cfg.url.empty())
    {
        reason = "缺少 url";
        return false;
    }

    out = std::move(cfg);
    return true;
}

}  // namespace mcp
