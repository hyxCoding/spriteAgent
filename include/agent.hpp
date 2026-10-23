#pragma once

#include <string>
#include <vector>
#include <llm_client.hpp>
#include "message/msg_base.hpp"

class Agent {
public:
    Agent(const Agent&) = delete;
    Agent& operator=(const Agent&) = delete;
    Agent(Agent&&) = delete;
    Agent& operator=(Agent&&) = delete;

    Agent() = default;
    ~Agent() = default;

    bool is_empty() const { return m_clients.empty(); }
    int current_client() const { return m_current_client; }
    int client_count() const { return m_clients.size(); }
    void set_max_turns(int turns) { m_max_turns = turns; }

    void add_client(const LLMClient& client);

    bool switch_client(int index);
    
    std::string run(std::vector<msg::Message>& msgs);

private:
    int m_max_turns = 100;
    int m_current_client = 0;
    std::vector<LLMClient> m_clients;
};