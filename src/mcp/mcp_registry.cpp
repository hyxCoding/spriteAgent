#include "mcp/mcp_registry.hpp"

#include <cstdio>
#include <set>
#include <utility>

#include "mcp/mcp_client.hpp"
#include "mcp/transport_http.hpp"

namespace mcp
{

namespace
{

// OpenAI 的 function name 上限是 64 个字符,只认 [A-Za-z0-9_-]
constexpr std::size_t kMaxToolName = 64;

// 只留协议允许的字符,其余一律换成下划线
std::string sanitize(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (const char c : s)
    {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
                        || c == '_' || c == '-';
        out.push_back(ok ? c : '_');
    }
    return out;
}

// FNV-1a 取 4 位十六进制。只在超长截断时用来区分名字,不需要抗碰撞
std::string short_hash(const std::string& s)
{
    std::uint32_t h = 2166136261u;
    for (const char c : s)
    {
        h ^= static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        h *= 16777619u;
    }

    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08x", h);
    return std::string(buf, 4);
}

// mcp__<server>__<tool>。超 64 字符截断 + 哈希后缀
// 哈希算的是原文,所以两个长名字截断后不会撞在一起
std::string make_registered_name(const std::string& server, const std::string& tool)
{
    std::string name = "mcp__" + sanitize(server) + "__" + sanitize(tool);
    if (name.size() <= kMaxToolName)
        return name;

    const std::string suffix = "_" + short_hash(server + "/" + tool);
    name.resize(kMaxToolName - suffix.size());
    name += suffix;
    return name;
}

}  // namespace

McpRegistry& McpRegistry::instance()
{
    static McpRegistry registry;
    return registry;
}

// Entry 里的 unique_ptr<McpClient> 要完整类型
McpRegistry::~McpRegistry() = default;

McpRegistry::Entry McpRegistry::make_entry(ServerConfig cfg)
{
    Entry e;
    e.cfg = std::move(cfg);
    e.client = std::make_unique<McpClient>(e.cfg, std::make_unique<HttpTransport>(e.cfg));
    return e;
}

void McpRegistry::set_servers(std::vector<ServerConfig> servers)
{
    // clear 会析构 Entry,~McpClient 里已关 transport
    m_servers.clear();

    m_servers.reserve(servers.size());
    for (auto& cfg : servers)
        m_servers.push_back(make_entry(std::move(cfg)));
}

bool McpRegistry::add_server(ServerConfig server)
{
    const std::string name = server.name;
    if (find_server(name) != nullptr)
        return false;  // 重名不动,要改就 update_server

    server.enabled = false;  // 默认停用
    m_servers.push_back(make_entry(std::move(server)));

    reload(name);  // 先缓存好,enable 时才不用等网络
    return true;
}

bool McpRegistry::remove_server(const std::string& name)
{
    for (auto it = m_servers.begin(); it != m_servers.end(); ++it)
    {
        if (it->cfg.name != name)
            continue;

        m_servers.erase(it);  // 析构时关连接
        return true;
    }
    return false;
}

bool McpRegistry::update_server(const std::string& name, ServerConfig server)
{
    Entry* e = find_server(name);
    if (e == nullptr)
        return false;

    server.enabled = e->cfg.enabled;  // 开关沿用原来的

    *e = make_entry(std::move(server));
    reload(e->cfg.name);  // 立刻按新配置拉一遍
    return true;
}

bool McpRegistry::enable(const std::string& name)
{
    return set_enabled(name, true);
}

bool McpRegistry::disable(const std::string& name)
{
    return set_enabled(name, false);
}

bool McpRegistry::set_enabled(const std::string& name, bool on)
{
    Entry* e = find_server(name);
    if (e == nullptr)
        return false;

    e->cfg.enabled = on;
    return true;
}

bool McpRegistry::load(const std::string& name)
{
    Entry* e = find_server(name);
    if (e == nullptr || !e->client)
        return false;

    // 有缓存就直接用。连接中途挂掉的交给 rebuild 那一层过滤,不在这里重连
    if (e->tools)
        return true;

    return reload(name);
}

bool McpRegistry::reload(const std::string& name)
{
    Entry* e = find_server(name);
    if (e == nullptr || !e->client)
        return false;

    // 旧缓存作废,连接打回 Idle 重新握手。不看 enabled:停用的也要先缓存
    e->tools.reset();
    e->last_error.clear();
    e->client->reset();

    if (!e->client->connect())
    {
        e->last_error = e->client->last_error();
        return false;
    }

    std::vector<ToolDef> fetched;
    if (!e->client->list_tools(fetched))
    {
        e->last_error = e->client->last_error();
        return false;
    }

    e->tools = std::move(fetched);
    return true;
}

std::vector<std::shared_ptr<const ToolEntry>> McpRegistry::tool_entries() const
{
    std::vector<std::shared_ptr<const ToolEntry>> out;

    // 注册名要全局唯一,跨 server 也要保证
    std::set<std::string> seen;

    for (const auto& e : m_servers)
    {
        // 停用的、没加载成功的、连接已经挂了的,都不进表
        if (!e.cfg.enabled || !e.tools || !e.client || e.client->state() == ConnState::Failed)
            continue;

        for (const ToolDef& t : *e.tools)
        {
            const std::string reg = make_registered_name(e.cfg.name, t.name);
            if (!seen.insert(reg).second)
                continue;  // 撞名就跳过,后到的让位

            auto entry = std::make_shared<ToolEntry>();
            entry->name = reg;
            entry->description = t.description.empty()
                                     ? ("MCP 工具 " + t.name + "(来自 " + e.cfg.name + ")")
                                     : t.description;
            entry->parameters = normalize_schema(t.schema);

            // 只捕获名字,不捕获 client —— 停用/删除后 call() 自然查不到
            const std::string server = e.cfg.name;
            const std::string tool = t.name;
            entry->fn = [server, tool](const std::string& args, ToolContext&)
            { return McpRegistry::instance().call(server, tool, args); };

            out.push_back(std::move(entry));
        }
    }

    return out;
}

std::vector<McpRegistry::Info> McpRegistry::list() const
{
    std::vector<Info> out;
    out.reserve(m_servers.size());

    for (const auto& e : m_servers)
    {
        Info info;
        info.name = e.cfg.name;
        info.enabled = e.cfg.enabled;
        info.state = e.client ? e.client->state() : ConnState::Idle;
        info.tools = e.tools ? e.tools->size() : 0;
        info.error = e.last_error;
        out.push_back(std::move(info));
    }

    return out;
}

Result<std::string>
McpRegistry::call(const std::string& server, const std::string& tool, const std::string& args)
{
    Entry* e = find_server(server);
    if (e == nullptr || !e->client)
        return make_error<std::string>(Err::ToolFailed, "MCP server " + server + " 已移除");

    if (!e->cfg.enabled)
        return make_error<std::string>(Err::ToolFailed, "MCP server " + server + " 已停用");

    auto res = e->client->call_tool(tool, args);
    if (!res)  // 调用失败不 reload,避免卡死在 reload 过程
    {
        e->last_error = res.detail;
    }

    // 原样透传,不包前缀
    return res;
}

McpRegistry::Entry* McpRegistry::find_server(const std::string& name)
{
    for (auto& e : m_servers)
    {
        if (e.cfg.name == name)
            return &e;
    }
    return nullptr;
}

const McpRegistry::Entry* McpRegistry::find_server(const std::string& name) const
{
    for (const auto& e : m_servers)
    {
        if (e.cfg.name == name)
            return &e;
    }
    return nullptr;
}

}  // namespace mcp
