#pragma once

#include <functional>
#include <json_fwd.hpp>
#include <optional>
#include <string>
#include <vector>

#include "llm_client.hpp"
#include "message/msg_base.hpp"

class Agent
{
   public:
    Agent(const Agent&) = delete;
    Agent& operator=(const Agent&) = delete;
    Agent(Agent&&) = delete;
    Agent& operator=(Agent&&) = delete;

    Agent(bool is_subagent = false);
    ~Agent() = default;

    bool is_empty() const
    {
        return m_clients.empty();
    }
    LLMClient current_client() const
    {
        return m_clients[m_current_client];
    }
    int client_count() const
    {
        return static_cast<int>(m_clients.size());
    }
    void set_max_turns(int turns)
    {
        m_max_turns = turns;
    }

    void add_client(const LLMClient& client);

    void set_debuger(const std::function<void(const nlohmann::json&)>& debuger)
    {
        m_debuger = debuger;
    }

    void set_reporter(const std::function<void(const std::string&)>& reporter)
    {
        m_reporter = reporter;
    }

    bool switch_client(int index);

    bool load_config(const std::string& path);

    // 跑一轮:用户这句话会先进入上下文,再交给模型
    std::string run(const std::string& user_input);

    // ---------- 上下文(归 Agent 所有) ----------
    // 用文件里的对话替换当前上下文;system 提示词以本 agent 自己的为准
    bool load_context(const std::string& path);
    // 把当前上下文写到文件
    bool save_context(const std::string& path);
    // 清空上下文
    void clear_context()
    {
        m_msgs.clear();
    }

    std::vector<std::string> client_names() const;

    const std::vector<LLMClient>& clients() const
    {
        return m_clients;
    }

   private:
    // 上下文压缩:system 保留,按「轮次 / 工具调用次数 / 全压」三种策略挑一种,
    // 把选定范围之前的内容交给当前模型压成摘要
    void compact_context(std::vector<msg::Message>& msgs);

    std::function<void(const nlohmann::json&)> m_debuger;
    std::function<void(const std::string&)> m_reporter;  // 汇报进度

    bool m_isSubagent = false;
    int m_max_turns = 200;
    int m_current_client = 0;
    std::optional<msg::Message> m_system_prompt;
    std::vector<LLMClient> m_clients;
    std::vector<msg::Message> m_msgs;  // 对话上下文
};