#include "agent.hpp"
#include "json.hpp"
#include "message/message.hpp"
#include "tools/tools.hpp"

using json = nlohmann::json;

void Agent::add_client(const LLMClient& client) { m_clients.push_back(client); }

bool Agent::switch_client(int index) {
    if (index >= 0 && index < m_clients.size()) {
        m_current_client = index;
        return true;
    }
    return false;
}

std::string Agent::run(std::vector<msg::Message>& msgs) {
    auto f = [](const std::vector<msg::Message>& msgs){// 待优化
        json body;
        body["messages"] = json::array();
        for (const auto& m : msgs) {
            body["messages"].push_back(msg::message_to_json(m));
        }
        return body.dump();
    };

    if (m_clients.empty()) return "当前无可用代理";

    int cnt = 0;
    while(cnt++ < m_max_turns) {
        std::string reply = m_clients[m_current_client].chat(f(msgs));
        if(reply.empty()) {
            return "代理请求失败";
        }   
        auto j = json::parse(reply, nullptr, false);
        if (j.is_discarded()) {
            msgs.push_back(
                msg::Message
                {
                    Role::System,
                    std::string("错误,此次返回内容不是合法json"),

                }
            );
            continue;
        }
        auto m = msg::json_to_message(j);
        
        if(m.has_value()) {
            msgs.push_back(*m);
            if(m->role != Role::Assistant) {
                msgs.push_back(
                    msg::Message
                    {
                        Role::System,
                        std::string("错误,此次返回内容中的role不是assistant"),

                    }
                );
            } else {
                if(m->tool_calls.empty()) { // 没有工具调用,任务结束
                    return m->content;
                } 
                
                else {
                    std::string result;
                    for(const auto& tc : m->tool_calls) {
                        result = result + "{" + Tools::instance().execute(tc.name, tc.arguments) + "}";
                    }
                    msgs.push_back(
                        msg::Message
                        {
                            Role::Tool,
                            result,
                            {},
                            m->tool_calls[0].id
                        }
                    );
                }
            }
        }
    }
    return "未在规定次数内完成任务";
}

