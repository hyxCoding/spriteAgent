#include "agent.hpp"
#include "json.hpp"
#include "message/message.hpp"
#include "tools/tools.hpp"
#include <utility>

using json = nlohmann::json;

// 压缩上下文:system 原样保留,最近两轮 user 起的原文原样保留,
// 中间那一段交给当前模型压成一段摘要,插在保留的尾部之前。
void Agent::compact_context(std::vector<msg::Message>& msgs) {
    // 0) 没有可用客户端或索引越界,什么都不做
    if (m_current_client < 0 || m_current_client >= static_cast<int>(m_clients.size())) return;

    // 1) 切点:从后往前数第 2 条 user 消息,它之前(不含)的全要压掉
    //    必须切在 user 上,否则尾部可能以孤立的 role=tool 开头,请求直接不合法
    const std::size_t head = (!msgs.empty() && msgs.front().role == Role::System) ? 1 : 0;
    std::size_t split = msgs.size();
    int seen_user = 0;
    for (std::size_t i = msgs.size(); i-- > head; ) {
        if (msgs[i].role == Role::User && ++seen_user == 2) { split = i; break; }
    }
    if (seen_user < 2 || split <= head) return;   // 不足两轮,或中间没东西可压

    const std::size_t kMaxMsgChars   = 2000;    // 摘要输入里单条消息最多取多少字符
    const std::size_t kMaxTotalChars = 40000;   // 摘要输入总字符上限

    // 按字符边界截断,别把中文切成半个
    auto clip = [](const std::string& s, std::size_t n) {
        if (s.size() <= n) return s;
        std::size_t cut = n;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        return s.substr(0, cut) + "...";
    };
    auto role_name = [](Role r) -> const char* {
        switch (r) {
            case Role::System:    return "system";
            case Role::User:      return "user";
            case Role::Assistant: return "assistant";
            case Role::Tool:      return "tool";
        }
        return "unknown";
    };

    // 2) 把中间部分拍平成纯文本;tool_calls 也带上,不然摘要不知道调过哪些工具
    std::vector<std::string> lines;
    lines.reserve(split - head);
    for (std::size_t i = head; i < split; ++i) {
        const msg::Message& m = msgs[i];
        std::string body = msg::text_of(m);
        for (const auto& tc : m.tool_calls) {
            body += " [调用工具 " + tc.name + " 参数 " + clip(tc.arguments, 300) + "]";
        }
        if (body.empty()) continue;   // 纯图片/音频消息,没有可摘的文本
        lines.push_back(std::string(role_name(m.role)) + ": " + clip(body, kMaxMsgChars));
    }
    if (lines.empty()) return;

    // 超预算时丢更早的,保住离当前最近的部分
    std::size_t begin = lines.size();
    std::size_t total = 0;
    while (begin > 0) {
        const std::size_t need = lines[begin - 1].size() + 1;
        if (total + need > kMaxTotalChars) break;
        total += need;
        --begin;
    }
    std::string transcript;
    transcript.reserve(total);
    for (std::size_t i = begin; i < lines.size(); ++i) {
        transcript += lines[i];
        transcript += '\n';
    }

    // 3) 让当前模型做摘要,不带 tools,避免它去调工具
    static const char* kPrompt =
        "你是对话压缩器。把下面这段对话记录压成一份摘要,供后续继续工作使用。\n"
        "要求:\n"
        "1. 只输出摘要正文,不要任何前后缀、不要 Markdown 标题。\n"
        "2. 必须保留:用户的目标与约束、已确认的决定、已完成的操作及产出(文件路径、命令结果)、"
        "尚未解决的问题、下一步计划。\n"
        "3. 丢弃寒暄、重复内容和推理过程;不要编造记录里没有的信息。\n"
        "4. 800 字以内,信息密度优先。";

    json req = json::array();
    req.push_back({{"role", "system"}, {"content", kPrompt}});
    req.push_back({{"role", "user"},   {"content", transcript}});

    auto reply = m_clients[m_current_client].chat(req, json::array());
    if (!reply) return;                       // 摘要请求失败就放弃这次压缩
    auto summarized = msg::json_to_message(*reply);
    if (!summarized) return;
    const std::string summary = msg::text_of(*summarized);
    if (summary.empty()) return;              // 空摘要会把历史直接抹掉,宁可不压

    // 4) 重组:system + 摘要 + 尾部原文
    std::vector<msg::Message> compacted;
    compacted.reserve(msgs.size() - split + head + 1);
    for (std::size_t i = 0; i < head; ++i) compacted.push_back(std::move(msgs[i]));
    compacted.push_back(msg::make_text_message(
        Role::User,
        "【上下文摘要】以下是本次会话早前内容的摘要,请据此继续,不要重复已完成的工作:\n" + summary));
    for (std::size_t i = split; i < msgs.size(); ++i) compacted.push_back(std::move(msgs[i]));
    msgs = std::move(compacted);
}

Agent::Agent(bool is_subagent) {
    if(is_subagent) {
        m_isSubagent = true;
        m_max_turns = 20;
        m_system_prompt = msg::get_system_prompt("D:/vscode_project/spriteAgent/res/subagent_system_prompt.json");
    }

    else {
        m_isSubagent = false;
        m_max_turns = 100;
        m_system_prompt = msg::get_system_prompt("D:/vscode_project/spriteAgent/res/system_prompt.json");
    }

}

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
        if (!m_system_prompt) return "读取系统提示词失败";
        msgs.insert(msgs.begin(), *m_system_prompt);
    }

    const json tools = Tools::instance().schema();

    int cnt = 0;
    while(cnt++ < m_max_turns) {
        // 0) 压缩上下文
        if(m_clients[m_current_client].needCompaction) {
            compact_context(msgs);
            m_clients[m_current_client].needCompaction = false;
        }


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
