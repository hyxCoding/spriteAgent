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
    if (m_clients.empty()) return "当前无可用代理";

    // 系统提示词统一从 message 模块取,只在开头插一次
    if (msgs.empty() || msgs.front().role != Role::System) {
        auto sp = msg::get_system_prompt();
        if (!sp) return "读取系统提示词失败";
        msgs.insert(msgs.begin(), std::move(*sp));
    }

    const json tools = Tools::instance().schema();

    int cnt = 0;
    while(cnt++ < m_max_turns) {
        // 1) 组装标准 messages 数组
        json messages = json::array();
        for (const auto& m : msgs) {
            auto jm = msg::message_to_json(m);
            if (!jm) continue;   // 非法 part(比如空 data 的图片)整条跳过,别把 null 塞进请求
            messages.push_back(std::move(*jm));
        }

        // 2) 发请求,拿回 choices[0].message
        auto reply = m_clients[m_current_client].chat(messages, tools);
        if (!reply) {
            return "代理请求失败";
        }

        auto m = msg::json_to_message(*reply);
        if (!m || m->role != Role::Assistant) {
            return "错误,模型返回的 assistant 消息不合法";
        }
        msgs.push_back(*m);   // assistant 消息(含 tool_calls)先进历史,标准要求如此

        // 3) 没有工具调用,任务结束
        if (m->tool_calls.empty()) {
            return msg::text_of(*m);   // 图片/音频 part 不参与返回文本
        }

        // 4) 每个 tool_call 回一条 role=tool 消息,id 一一对应
        for (const auto& tc : m->tool_calls) {
            msg::Message tool_msg = msg::make_text_message(
                Role::Tool, Tools::instance().execute(tc.name, tc.arguments));
            tool_msg.tool_call_id = tc.id;
            msgs.push_back(std::move(tool_msg));
        }
    }
    return "未在规定次数内完成任务";
}
