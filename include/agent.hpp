#pragma once

#include <string>
#include <vector>
#include <optional>
#include <functional>
#include "llm_client.hpp"
#include "message/msg_base.hpp"

class Agent {
public:
    Agent(const Agent&) = delete;
    Agent& operator=(const Agent&) = delete;
    Agent(Agent&&) = delete;
    Agent& operator=(Agent&&) = delete;

    Agent(bool is_subagent = false);
    ~Agent() = default;

    bool is_empty() const { return m_clients.empty(); }
    LLMClient current_client() const { return m_clients[m_current_client]; }
    int client_count() const { return m_clients.size(); }
    void set_max_turns(int turns) { m_max_turns = turns; }

    void add_client(const LLMClient& client);

    void set_debuger(const std::function<void(const nlohmann::json&)>& debuger) { m_debuger = debuger; }

    void set_reporter(const std::function<void(const std::string&)>& reporter) { m_reporter = reporter; }

    bool switch_client(int index);

    bool load_config(const std::string& path);
    
    std::string run(std::vector<msg::Message>& msgs);

private:
    // 上下文压缩:system 保留,按「轮次 / 工具调用次数 / 全压」三种策略挑一种,
    // 把选定范围之前的内容交给当前模型压成摘要
    void compact_context(std::vector<msg::Message>& msgs);
    
    std::function<void(const nlohmann::json&)> m_debuger;
    std::function<void(const std::string&)> m_reporter;// 汇报进度

    bool m_isSubagent = false;
    int m_max_turns = 200;
    int m_current_client = 0;
    std::optional<msg::Message> m_system_prompt;
    std::vector<LLMClient> m_clients;
};