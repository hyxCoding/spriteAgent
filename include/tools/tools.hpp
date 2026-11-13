#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "adapter/types.hpp"  // ToolInfos 就是适配层的中性工具声明 ToolSpec 的数组
#include "llm_client.hpp"     // 子代理要按值造一个 LLMClient,这里需要完整类型

using ToolInfos = std::vector<adapter::ToolSpec>;

class Tools
{
   public:
    Tools(const Tools&) = delete;
    Tools(Tools&&) = delete;
    Tools& operator=(const Tools&) = delete;
    Tools& operator=(Tools&&) = delete;

    ~Tools() = default;

    static Tools& instance()
    {
        static Tools tools;
        return tools;
    }

    std::string execute(const std::string& name, const std::string& argument);

    // ---------- 三个外部注入的客户端来源 ----------
    // 三个都默认返回 LLMClient{}(config.hpp 里的默认配置)。想让工具跟随主代理,
    // 就把它们 set 成 [&agent] { return agent.current_client(); }
    void set_subagent_provider(std::function<LLMClient()> provider);
    void set_vision_provider(std::function<LLMClient()> provider);
    void set_image_gen_provider(std::function<LLMClient()> provider);

    const ToolInfos& get_tool_info() const
    {
        return m_tools_info;
    }

    const ToolInfos& get_subagent_tool_info() const
    {
        return m_subagent_tools_info;
    }

   private:
    Tools();

    // 一个工具的注册信息:给模型看的说明 + 参数 JSON Schema 文本 + 真正的实现
    struct Entry
    {
        std::string description;
        std::string parameters;  // JSON Schema,注册时写死,取用时再解析
        std::function<std::string(const std::string&)> fn;
    };

    std::map<std::string, Entry> m_tools;

    ToolInfos m_tools_info;

    ToolInfos m_subagent_tools_info;  // 给子代理的那份,少了 spawn_subagent

    // 三个回调各自的默认来源。任何一个没注入时,对应工具会拿到一份默认配置的客户端
    std::function<LLMClient()> m_subagent_provider = [] { return LLMClient{}; };
    std::function<LLMClient()> m_vision_provider = [] { return LLMClient{}; };
    std::function<LLMClient()> m_image_gen_provider = [] { return LLMClient{}; };
};
