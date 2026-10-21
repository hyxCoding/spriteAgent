#include "agent.hpp"
#include "json.hpp"
#include "message/message.hpp"
#include "tools/tools.hpp"
#include <utility>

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
            auto jm = msg::message_to_json(m);
            if (!jm) continue;   // 非法 part(比如空 data 的图片)整条跳过,别把 null 塞进请求
            body["messages"].push_back(std::move(*jm));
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
                msg::make_text_message(Role::System, "错误,此次返回内容不是合法json")
            );
            continue;
        }
        auto m = msg::json_to_message(j);
        
        if(m.has_value()) {
            msgs.push_back(*m);
            if(m->role != Role::Assistant) {
                msgs.push_back(
                    msg::make_text_message(Role::System, "错误,此次返回内容中的role不是assistant")
                );
            } else {
                if(m->tool_calls.empty()) { // 没有工具调用,任务结束
                    return msg::text_of(*m);   // 图片/音频 part 不参与返回文本
                } 
                
                else {
                    std::string result;
                    for(const auto& tc : m->tool_calls) {
                        result = result + "{" + Tools::instance().execute(tc.name, tc.arguments) + "}";
                    }
                    msg::Message tool_msg = msg::make_text_message(Role::Tool, std::move(result));
                    tool_msg.tool_call_id = m->tool_calls[0].id;   // 回填对应的调用 id
                    msgs.push_back(std::move(tool_msg));
                }
            }
        }
    }
    return "未在规定次数内完成任务";
}

