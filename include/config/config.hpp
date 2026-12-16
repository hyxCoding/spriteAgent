#pragma once

#include <json.hpp>
#include <string>
#include <vector>

#include "llm_config.hpp"
#include "mcp/mcp_types.hpp"

class Agent;

namespace mcp
{
class McpRegistry;
}

// 配置文件读取与装配:读文件、切分顶层结构、把结果塞进运行时对象。
// 两个前端(cli / gui)共用这一份;Agent 和 McpRegistry 只认 set,不知道"配置文件"这回事
namespace config
{

// 配置文件的默认位置。将来加 --config 只改这里
struct ConfigPaths
{
    std::string config = "config.json";
};

struct AppConfig
{
    std::vector<LLMConfig> models;

    // 全是 0-based。-1 表示"没配,跟随 chat"
    int chat = 0;
    int vision = -1;
    int image_gen = -1;

    std::vector<mcp::ServerConfig> servers;
};

// 加载结果。ok=false 时 error 有效;warnings 是"跳过某条但继续"的原因
struct ConfigReport
{
    bool ok = true;
    std::string error;
    std::vector<std::string> warnings;
};

// ---------- 纯函数:不碰文件,测试直接喂 json ----------

// 从配置文件的 llm 段填 models / chat / 两个外部模型索引
void parse_llm_config(const nlohmann::json& root, AppConfig& cfg, ConfigReport& report);

// 从配置文件的 mcp 段填 servers,不可用的条目进 warnings
void parse_mcp_servers(const nlohmann::json& root,
                       std::vector<mcp::ServerConfig>& out,
                       std::vector<std::string>& warnings);

// ---------- 带 IO 的 ----------

// 读配置文件,按 llm / mcp 两段切分。只做 IO 和顶层切分,
// 字段语义交给各模块的 from_json
AppConfig load_config(const ConfigPaths& paths, ConfigReport& report);

// 把配置塞进运行时对象。极薄,只调 set。
// 系统提示词不在这里,由各前端自己注入(cli/include/prompts.hpp、gui/include/prompts.hpp)
void apply(const AppConfig& cfg, Agent& agent, mcp::McpRegistry& registry);

}  // namespace config
