#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "adapter/types.hpp"  // ToolInfo 就是适配层的中性工具声明 ToolSpec
#include "llm_client.hpp"     // 子代理要按值造一个 LLMClient,这里需要完整类型

using ToolInfo = adapter::ToolSpec;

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

    // 子代理用哪个客户端。默认返回 LLMClient{}(config.hpp 里的默认配置)。
    // 想让子代理跟随主代理的模型/密钥,启动时注入一次即可:
    //   Tools::instance().set_client_provider([&] { return dots; });
    void set_client_provider(std::function<LLMClient()> provider);

    const std::vector<ToolInfo>& get_tool_info() const { return m_tools_info; }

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

    std::vector<ToolInfo> m_tools_info;

    // 子代理的客户端来源。每次 spawn 取一份拷贝,子代理不跟主代理共用同一个客户端对象
    std::function<LLMClient()> m_client_provider = [] { return LLMClient{}; };
};
