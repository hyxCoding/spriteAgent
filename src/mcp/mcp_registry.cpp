#include "mcp/mcp_registry.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

#include "json.hpp"
#include "json_util.hpp"
#include "mcp/transport_http.hpp"

namespace mcp
{

using adapter::Err;
using adapter::make_error;
using nlohmann::json;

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

// mcp__<server>__<tool>。超 64 字符就截断 + 哈希后缀 ——
// 哈希算的是 server/tool 的原文,所以两个长名字截断后不会撞在一起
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

// MCP 的 inputSchema 质量参差:有的缺 properties,有的给 null。
// 这里只补齐项目约定必需的两个字段,其余原样保留(required 之类不能丢)
nlohmann::json schema_or_default(nlohmann::json schema)
{
    if (!schema.is_object())
        schema = nlohmann::json::object();

    if (!schema.contains("type"))
        schema["type"] = "object";
    if (!schema.contains("properties") || !schema["properties"].is_object())
        schema["properties"] = nlohmann::json::object();

    return schema;
}

}  // namespace

McpRegistry& McpRegistry::instance()
{
    static McpRegistry registry;
    return registry;
}

bool McpRegistry::load(const std::string& path)
{
    m_path = path;
    m_load_error.clear();
    m_warnings.clear();

    close_all();
    m_servers.clear();
    m_snapshot.clear();
    m_index.clear();
    ++m_revision;  // 配置换了,快照必须重建

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs)
        return true;  // 没有 mcp.json 是正常状态,不是错误

    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ifs.close();

    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object())
    {
        m_load_error = "MCP 配置不是合法的 JSON 对象: " + path;
        return false;
    }

    const auto servers = root.find("mcpServers");
    if (servers == root.end() || !servers->is_object())
        return true;

    for (const auto& item : servers->items())
    {
        const std::string name = item.key();
        const json& c = item.value();

        if (!c.is_object())
        {
            m_warnings.push_back(name + ": 配置不是 JSON 对象,已跳过");
            continue;
        }

        ServerConfig cfg;
        cfg.name = name;

        // 配置是手写的,类型写错不能让它抛出去 —— 一律用不抛的取值工具
        std::string type = "http";
        json_util::get_str_opt(c, "type", type);

        if (type == "http")
            cfg.kind = TransportKind::Http;
        else if (type == "stdio")
            cfg.kind = TransportKind::Stdio;
        else
        {
            m_warnings.push_back(name + ": 未知的 type " + type + ",已跳过");
            continue;
        }

        json_util::get_str_opt(c, "url", cfg.url);
        json_util::get_bool_opt(c, "enabled", true, cfg.enabled);
        json_util::get_int_opt(c, "timeout_ms", cfg.timeout_ms);
        if (cfg.timeout_ms <= 0)
            cfg.timeout_ms = 60000;

        if (c.contains("headers") && c["headers"].is_object())
        {
            for (const auto& h : c["headers"].items())
            {
                if (h.value().is_string())
                    cfg.headers.emplace_back(h.key(), h.value().get<std::string>());
            }
        }

        // stdio 的字段先读进来。等 transport_stdio 接上时,配置格式不用再动
        json_util::get_str_opt(c, "command", cfg.command);
        if (c.contains("args") && c["args"].is_array())
        {
            for (const auto& a : c["args"])
            {
                if (a.is_string())
                    cfg.args.push_back(a.get<std::string>());
            }
        }
        if (c.contains("env") && c["env"].is_object())
        {
            for (const auto& e : c["env"].items())
            {
                if (e.value().is_string())
                    cfg.env.emplace_back(e.key(), e.value().get<std::string>());
            }
        }

        if (cfg.kind == TransportKind::Stdio)
        {
            m_warnings.push_back(name + ": 本期只支持 http 传输,stdio 配置已跳过");
            continue;
        }
        if (cfg.url.empty())
        {
            m_warnings.push_back(name + ": 缺少 url,已跳过");
            continue;
        }

        Entry e;
        e.cfg = cfg;
        e.client = std::make_unique<McpClient>(cfg, std::make_unique<HttpTransport>(cfg));
        m_servers.push_back(std::move(e));
    }
    return true;
}

bool McpRegistry::reload()
{
    if (m_path.empty())
    {
        m_load_error = "还没有加载过 MCP 配置,没有可重载的文件";
        return false;
    }
    return load(m_path);
}

bool McpRegistry::enable(const std::string& name)
{
    Entry* e = find_server(name);
    if (e == nullptr)
        return false;

    e->cfg.enabled = true;
    e->last_error.clear();
    if (e->client)
        e->client->reset();  // 打回 Idle,下次快照重新握手

    ++m_revision;
    return true;
}

bool McpRegistry::disable(const std::string& name)
{
    Entry* e = find_server(name);
    if (e == nullptr)
        return false;

    e->cfg.enabled = false;
    e->tools.clear();
    e->last_error.clear();
    if (e->client)
        e->client->reset();

    ++m_revision;
    return true;
}

const std::vector<adapter::ToolSpec>& McpRegistry::snapshot()
{
    if (m_built_revision != m_revision)
        rebuild_snapshot();
    return m_snapshot;
}

const std::vector<std::shared_ptr<const ToolEntry>>& McpRegistry::tool_entries()
{
    // snapshot() 负责在 revision 变化时重建 m_snapshot(可能连网)。
    // 这里不重复判断,只关心"定义缓存"自己那一版
    snapshot();

    if (m_built_entries_revision == m_revision)
        return m_entries;

    rebuild_entries();
    return m_entries;
}

void McpRegistry::rebuild_entries()
{
    m_entries.clear();
    m_entries.reserve(m_snapshot.size());

    for (const auto& t : m_snapshot)
    {
        auto e = std::make_shared<ToolEntry>();
        e->name = t.name;
        e->description = t.description;
        e->parameters = t.parameters;

        // 只捕获注册名,不捕获 client:server 停用 / reload 之后,
        // call() 在索引里查不到这个名字,自然返回失败。
        // 捕获 client 指针会绕过这层判断,打到已经脱管的连接上
        const std::string registered = t.name;
        e->fn = [registered](const std::string& args, ToolContext&)
        { return McpRegistry::instance().call(registered, args); };

        m_entries.push_back(std::move(e));
    }

    m_built_entries_revision = m_revision;
}

adapter::Result<std::string> McpRegistry::call(const std::string& registered,
                                               const std::string& args)
{
    const auto it = m_index.find(registered);
    if (it == m_index.end())
    {
        return make_error<std::string>(
            Err::ToolFailed, "找不到工具 " + registered + "(MCP 工具可能已停用,可用 /mcp 查看)");
    }

    const Target& t = it->second;
    if (t.server >= m_servers.size() || !m_servers[t.server].client)
        return make_error<std::string>(Err::ToolFailed,
                                       "MCP 工具 " + registered + " 所属的 server 已移除");

    Entry& e = m_servers[t.server];
    if (!e.cfg.enabled)
        return make_error<std::string>(Err::ToolFailed, "MCP server " + e.cfg.name + " 已停用");

    auto res = e.client->call_tool(t.tool, args);
    if (!res)
    {
        e.last_error = res.detail;
        // 只有连接真的挂了才让快照重建。参数写错这类业务失败不该触发重连,
        // 否则模型每犯一次错,下一轮就要把所有 server 重新 tools/list 一遍
        if (e.client->state() == ConnState::Failed)
            ++m_revision;
    }

    // 原样透传:Err 和 detail 都已经是对的,不再包一层前缀
    return res;
}

std::vector<std::string> McpRegistry::names() const
{
    std::vector<std::string> out;
    out.reserve(m_servers.size());
    for (const auto& e : m_servers)
        out.push_back(e.cfg.name);
    return out;
}

ConnState McpRegistry::state(const std::string& name) const
{
    const Entry* e = find_server(name);
    if (e == nullptr || !e->cfg.enabled)
        return ConnState::Disabled;
    return e->client ? e->client->state() : ConnState::Idle;
}

std::string McpRegistry::last_error(const std::string& name) const
{
    const Entry* e = find_server(name);
    return (e == nullptr) ? std::string() : e->last_error;
}

std::size_t McpRegistry::tool_count(const std::string& name) const
{
    const Entry* e = find_server(name);
    return (e == nullptr) ? 0 : e->tools.size();
}

void McpRegistry::close_all()
{
    for (auto& e : m_servers)
    {
        if (e.client)
            e.client->reset();
    }
}

void McpRegistry::rebuild_snapshot()
{
    m_snapshot.clear();
    m_index.clear();

    for (std::size_t si = 0; si < m_servers.size(); ++si)
    {
        Entry& e = m_servers[si];
        e.tools.clear();

        if (!e.cfg.enabled || !e.client)
            continue;

        // Failed 不自动重试:自动重连会在每轮引入不可控延迟,而且用户看不见。
        // 要恢复就 /mcp enable 或 /mcp reload
        if (e.client->state() == ConnState::Failed)
            continue;

        if (e.client->state() != ConnState::Ready && !e.client->connect())
        {
            e.last_error = e.client->last_error();
            continue;  // 失败隔离:只跳过这一个,继续后面的 server
        }

        if (!e.client->list_tools(e.tools))
        {
            e.last_error = e.client->last_error();
            continue;
        }

        for (const ToolDef& t : e.tools)
        {
            const std::string reg = make_registered_name(e.cfg.name, t.name);
            if (m_index.find(reg) != m_index.end())
            {
                // 清洗 + 截断后撞名。宁可少一个,也不能让模型看到两个同名工具
                e.last_error = "工具 " + t.name + " 的注册名 " + reg + " 与已有工具重名,已跳过";
                continue;
            }

            adapter::ToolSpec spec;
            spec.name = reg;
            spec.description = t.description.empty()
                                   ? ("MCP 工具 " + t.name + "(来自 " + e.cfg.name + ")")
                                   : t.description;
            spec.parameters = schema_or_default(t.schema);

            m_index[reg] = Target{si, t.name};
            m_snapshot.push_back(std::move(spec));
        }
    }

    m_built_revision = m_revision;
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
