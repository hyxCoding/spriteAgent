#include "cli/config.hpp"

#include <filesystem>
#include <fstream>
#include <utility>

#include "agent.hpp"
#include "common/encoding.hpp"
#include "common/json_util.hpp"
#include "mcp/mcp_registry.hpp"

namespace fs = std::filesystem;

namespace cli
{

namespace
{

// 读文件并解析。文件不存在、打不开、内容不是 JSON 都算失败,error 里是原因
bool read_json(const std::string& path, nlohmann::json& j, std::string& error)
{
    error.clear();
    j = nlohmann::json();

    std::error_code ec;
    if (!fs::exists(encoding::to_path(path), ec))
    {
        error = "找不到配置文件 " + path;
        return false;
    }

    std::ifstream f(encoding::to_path(path), std::ios::binary);
    if (!f.is_open())
    {
        error = "无法读取 " + path;
        return false;
    }

    j = nlohmann::json::parse(f, nullptr, false);
    if (j.is_discarded())
    {
        error = path + " 不是合法 JSON";
        return false;
    }
    return true;
}

// 1-based 配置索引转 0-based。没写 / 类型不对 / 越界都返回 -1(跟随 use)
int pick_index(const nlohmann::json& root,
               const char* key,
               int count,
               std::vector<std::string>& warnings)
{
    const auto it = root.find(key);
    if (it == root.end())
        return -1;

    if (!it->is_number_integer())
    {
        warnings.push_back(std::string(key) + " 必须是整数,已忽略");
        return -1;
    }

    const int n = it->get<int>();
    if (n < 1 || n > count)
    {
        warnings.push_back(std::string(key) + "=" + std::to_string(n) + " 超出范围 1.."
                           + std::to_string(count) + ",已忽略");
        return -1;
    }
    return n - 1;
}

}  // namespace

void parse_llm_config(const nlohmann::json& root, AppConfig& cfg, ConfigReport& report)
{
    const auto models = root.find("models");
    if (models == root.end() || !models->is_array() || models->empty())
    {
        report.ok = false;
        report.error = "缺少非空的 models 数组";
        return;
    }

    for (const auto& c : *models)
    {
        if (!c.is_object())
        {
            report.warnings.push_back("models 里有非对象条目,已跳过");
            continue;
        }
        cfg.models.push_back(LLMConfig::from_json(c));
    }

    if (cfg.models.empty())
    {
        report.ok = false;
        report.error = "models 里没有可用的模型配置";
        return;
    }

    const int n = static_cast<int>(cfg.models.size());

    // chat 从 1 开始,缺省 1。越界算致命:没有当前客户端什么都跑不了
    int chat = 1;
    json_util::get_int_opt(root, "chat", chat);
    if (chat < 1 || chat > n)
    {
        report.ok = false;
        report.error = "chat=" + std::to_string(chat) + " 超出范围 1.." + std::to_string(n);
        return;
    }
    cfg.chat = chat - 1;

    // 三个外部模型:没写就跟随 chat,写了但非法只警告
    cfg.vision = pick_index(root, "vision", n, report.warnings);
    cfg.image_gen = pick_index(root, "image_gen", n, report.warnings);
    cfg.subagent = pick_index(root, "subagent", n, report.warnings);
}

void parse_mcp_servers(const nlohmann::json& root,
                       std::vector<mcp::ServerConfig>& out,
                       std::vector<std::string>& warnings)
{
    const auto servers = root.find("servers");
    if (servers == root.end() || !servers->is_object())
        return;  // 没配 MCP 是正常状态

    for (const auto& item : servers->items())
    {
        const std::string name = item.key();
        mcp::ServerConfig cfg;
        std::string reason;
        if (!mcp::ServerConfig::from_json(name, item.value(), cfg, reason))
        {
            warnings.push_back(name + ": " + reason + ",已跳过");
            continue;
        }
        out.push_back(std::move(cfg));
    }
}

AppConfig load_config(const ConfigPaths& paths, ConfigReport& report)
{
    AppConfig cfg;
    report = ConfigReport{};

    std::string error;
    nlohmann::json root;
    if (!read_json(paths.config, root, error))
    {
        report.ok = false;
        report.error = error;
        return cfg;
    }
    if (!root.is_object())
    {
        report.ok = false;
        report.error = paths.config + " 的根节点不是 JSON 对象";
        return cfg;
    }

    // ---- 模型:必须配,缺了什么都跑不起来 ----
    const auto llm = root.find("llm");
    if (llm == root.end() || !llm->is_object())
    {
        report.ok = false;
        report.error = "缺少 llm 段(或它不是 JSON 对象)";
        return cfg;
    }
    parse_llm_config(*llm, cfg, report);
    if (!report.ok)
        return cfg;

    // ---- MCP:可选段,缺了就是没配 MCP ----
    const auto mcp = root.find("mcp");
    if (mcp != root.end())
    {
        if (!mcp->is_object())
            report.warnings.push_back("mcp 段不是 JSON 对象,已忽略");
        else
            parse_mcp_servers(*mcp, cfg.servers, report.warnings);
    }

    return cfg;
}

void apply(const AppConfig& cfg, Agent& agent, mcp::McpRegistry& registry)
{
    std::vector<LLMClient> clients;
    clients.reserve(cfg.models.size());
    for (const LLMConfig& c : cfg.models)
    {
        LLMClient client;
        client.config = c;
        clients.push_back(std::move(client));
    }
    agent.set_clients(std::move(clients));
    agent.switch_client(cfg.chat);

    // 三个外部模型:配置里写了才覆盖,没写跟随当前对话客户端
    const auto pick = [&agent](int index) -> const LLMClient*
    {
        if (index < 0 || index >= agent.client_count())
            return nullptr;
        return &agent.clients()[static_cast<std::size_t>(index)];
    };

    if (const LLMClient* c = pick(cfg.vision))
        agent.set_vision_client(*c);
    if (const LLMClient* c = pick(cfg.image_gen))
        agent.set_image_gen_client(*c);
    if (const LLMClient* c = pick(cfg.subagent))
        agent.set_subagent_client(*c);

    registry.set_servers(cfg.servers);
}

}  // namespace cli
