#include "tools/tools.hpp"

#include <json.hpp>
#include <memory>
#include <utility>

#include "common/log.hpp"
#include "tools/tool_context.hpp"

nlohmann::json normalize_schema(nlohmann::json schema)
{
    if (!schema.is_object())
        schema = nlohmann::json::object();

    // 协议层和测试都假定这两项存在,缺了就地补上
    if (!schema.contains("type") || !schema["type"].is_string())
        schema["type"] = "object";
    if (!schema.contains("properties") || !schema["properties"].is_object())
        schema["properties"] = nlohmann::json::object();
    return schema;
}

nlohmann::json make_schema(const char* text)
{
    nlohmann::json value = nlohmann::json::parse(text, nullptr, false);
    if (!value.is_object())
    {
        // 注册项是写死在源码里的常量,写错属于编码失误。这里不抛(项目不抛异常),
        // 但要让它出声 —— 静默退化成"无参数工具"比直接崩更难查
        logging::warn("[工具注册] schema 不是合法的 JSON 对象,已退化为无参数: "
                      + std::string(text));
    }

    return normalize_schema(std::move(value));
}

void Tools::add(std::shared_ptr<const ToolEntry> entry)
{
    if (!entry || entry->name.empty())
    {
        logging::warn("[工具注册] 工具定义为空或没有名字,已跳过");
        return;
    }

    // 先把名字取出来:下面 move 之后 entry 就空了
    const std::string name = entry->name;
    const auto inserted = m_tools.emplace(name, std::move(entry)).second;
    if (!inserted)
    {
        logging::warn("[工具注册] 工具名重复,已保留先注册的那份: " + name);
    }
}

void Tools::clear()
{
    m_tools.clear();
}

bool Tools::contains(const std::string& name) const
{
    return m_tools.find(name) != m_tools.end();
}

ToolInfos Tools::get_tools() const
{
    ToolInfos out;
    out.reserve(m_tools.size());

    for (const auto& kv : m_tools)
    {
        const ToolEntry& e = *kv.second;
        out.push_back(ToolSpec{e.name, e.description, e.parameters});
    }
    return out;
}

ToolResult
Tools::execute(const std::string& name, const std::string& argument, ToolContext& ctx) const
{
    // 前置检查放在唯一的入口,而不是散进每个工具实现:
    // 1) 已取消 —— 不再启动任何新的副作用
    if (ctx.cancelled != nullptr && ctx.cancelled->load())
    {
        return tool_fail("任务已取消,工具 " + name + " 未执行");
    }

    // 2) 已超时
    if (ctx.out_of_time())
    {
        return tool_fail("已超过本轮截止时间,工具 " + name + " 未执行");
    }

    // 3) 查表。所有来源的工具都在同一张表里,没有第二层分派;
    //    子代理的表里本来就没有 spawn_subagent,所以"不许套娃"不需要运行时判断
    const auto it = m_tools.find(name);
    if (it == m_tools.end())
        return tool_fail("找不到工具 " + name);

    return it->second->fn(argument, ctx);
}
