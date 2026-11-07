#include "agent.hpp"

#include <fstream>
#include <utility>

#include "adapter/adapter.hpp"
#include "adapter/bridge.hpp"
#include "encoding.hpp"
#include "json.hpp"
#include "message/message.hpp"
#include "tools/tools.hpp"

using json = nlohmann::json;

// 压缩上下文:system 原样保留,中间一段交给当前模型压成摘要。
// 按先后顺序挑一种策略,命中即止:
//   1) 对话轮次 > kKeepRounds        -> 保留最近 kKeepRounds 轮 user 起的原文,压缩更早的;
//   2) 轮次不足但工具调用 > kKeepTools -> 保留最近 kKeepTools 次工具调用及其结果,
//                                      当前那条 user 指令单独保住,只压工具往返;
//   3) 两者都不满足                   -> 说明体积来自若干条极长的工具调用/结果,
//                                      把整段历史压成摘要,只留最后一条 user 当落脚点。
void Agent::compact_context(std::vector<msg::Message>& msgs)
{
    // 0) 没有可用客户端或索引越界,什么都不做
    if (m_current_client < 0 || m_current_client >= static_cast<int>(m_clients.size()))
        return;

    const int kKeepRounds = 3;  // 策略 1:保留最近几轮对话
    const int kKeepTools = 6;   // 策略 2:保留最近几次工具调用(一条 assistant 消息算一次)

    const std::size_t head = (!msgs.empty() && msgs.front().role == Role::System) ? 1 : 0;
    if (msgs.size() <= head + 1)
        return;  // 除 system 外只有一条,没什么可压

    // 1) 先摸清结构:轮次数、工具调用次数、最后一条 user 在哪
    std::size_t last_user = msgs.size();
    int rounds = 0;
    int tool_rounds = 0;
    for (std::size_t i = head; i < msgs.size(); ++i)
    {
        if (msgs[i].role == Role::User)
        {
            ++rounds;
            last_user = i;
        }
        else if (msgs[i].role == Role::Assistant && !msgs[i].tool_calls.empty())
        {
            ++tool_rounds;
        }
    }

    // 2) 按顺序选策略,定下切点 split 和「最后一条 user 是否单独保住」
    std::size_t split = msgs.size();  // 尾部原文从 split 开始
    bool keep_user = false;           // 最后一条 user 提到摘要后面原样保留

    if (rounds > kKeepRounds)
    {
        // 策略 1:从后往前数第 kKeepRounds 条 user,它之前(不含)的全压掉
        //        必须切在 user 上,否则尾部可能以孤立的 role=tool 开头,请求直接不合法
        int seen = 0;
        for (std::size_t i = msgs.size(); i-- > head;)
        {
            if (msgs[i].role == Role::User && ++seen == kKeepRounds)
            {
                split = i;
                break;
            }
        }
    }
    else if (tool_rounds > kKeepTools)
    {
        // 策略 2:从后往前数第 kKeepTools 条带 tool_calls 的 assistant,切在它身上
        int seen = 0;
        for (std::size_t i = msgs.size(); i-- > head;)
        {
            if (msgs[i].role == Role::Assistant && !msgs[i].tool_calls.empty()
                && ++seen == kKeepTools)
            {
                split = i;
                break;
            }
        }
        // 当前任务指令不能跟着压掉:它落在切点之前就单独提到摘要后面保留
        keep_user = (last_user < split);
    }
    else
    {
        // 策略 3:整段历史都进摘要,只留最后一条 user 当落脚点
        split = msgs.size();
        keep_user = (last_user < msgs.size());
    }

    if (split <= head)
        return;  // 切点在最前,没有可压的内容

    const std::size_t kMaxMsgChars = 2000;     // 摘要输入里单条消息最多取多少字符
    const std::size_t kMaxTotalChars = 40000;  // 摘要输入总字符上限

    // 按字符边界截断,别把中文切成半个
    auto clip = [](const std::string& s, std::size_t n)
    {
        if (s.size() <= n)
            return s;
        std::size_t cut = n;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
            --cut;
        return s.substr(0, cut) + "...";
    };
    auto role_name = [](Role r) -> const char*
    {
        switch (r)
        {
        case Role::System:
            return "system";
        case Role::User:
            return "user";
        case Role::Assistant:
            return "assistant";
        case Role::Tool:
            return "tool";
        }
        return "unknown";
    };

    // 3) 把要压的部分拍平成纯文本;tool_calls 也带上,不然摘要不知道调过哪些工具
    std::vector<std::string> lines;
    lines.reserve(split - head);
    for (std::size_t i = head; i < split; ++i)
    {
        if (keep_user && i == last_user)
            continue;  // 这条已经原样保留,不再进摘要
        const msg::Message& m = msgs[i];
        std::string body = m.text;
        for (const auto& tc : m.tool_calls)
        {
            body += " [调用工具 " + tc.name + " 参数 " + clip(tc.arguments, 300) + "]";
        }
        if (body.empty())
            continue;  // 只有 tool_calls 没文字的,前面已经拼进去了;真空的就跳过
        lines.push_back(std::string(role_name(m.role)) + ": " + clip(body, kMaxMsgChars));
    }
    if (lines.empty())
        return;

    // 超预算时丢更早的,保住离当前最近的部分
    std::size_t begin = lines.size();
    std::size_t total = 0;
    while (begin > 0)
    {
        const std::size_t need = lines[begin - 1].size() + 1;
        if (total + need > kMaxTotalChars)
            break;
        total += need;
        --begin;
    }
    std::string transcript;
    transcript.reserve(total);
    for (std::size_t i = begin; i < lines.size(); ++i)
    {
        transcript += lines[i];
        transcript += '\n';
    }

    // 4) 让当前模型做摘要,不带 tools,避免它去调工具
    static const char* kPrompt =
        "你是对话压缩器。把下面这段对话记录压成一份摘要,供后续继续工作使用。\n"
        "要求:\n"
        "1. 只输出摘要正文,不要任何前后缀、不要 Markdown 标题。\n"
        "2. 必须保留:用户的目标与约束、已确认的决定、已完成的操作及产出(文件路径、命令结果)、"
        "尚未解决的问题、下一步计划。\n"
        "3. 丢弃寒暄、重复内容和推理过程;不要编造记录里没有的信息。\n"
        "4. 800 字以内,信息密度优先。";

    std::vector<msg::Message> req_msgs;
    req_msgs.push_back(msg::make_text_message(Role::System, kPrompt));
    req_msgs.push_back(msg::make_text_message(Role::User, transcript));

    adapter::ChatRequest req;
    req.messages = &req_msgs;

    auto reply = m_clients[m_current_client].chat(req);
    if (!reply)
        return;  // 摘要请求失败就放弃这次压缩
    const std::string summary = reply.value.message.text;
    if (summary.empty())
        return;  // 空摘要会把历史直接抹掉,宁可不压

    // 5) 重组:system + 摘要 + (原样保留的最后一条 user) + 尾部原文
    //    摘要在前、指令在后,模型更容易抓住当前该做什么
    std::vector<msg::Message> compacted;
    compacted.reserve(head + 1 + (keep_user ? 1 : 0) + (msgs.size() - split));
    for (std::size_t i = 0; i < head; ++i)
        compacted.push_back(std::move(msgs[i]));
    compacted.push_back(msg::make_text_message(
        Role::User,
        "[上下文摘要]以下是本次会话早前内容的摘要,请据此继续,不要重复已完成的工作:\n" + summary));
    if (keep_user)
        compacted.push_back(std::move(msgs[last_user]));
    for (std::size_t i = split; i < msgs.size(); ++i)
        compacted.push_back(std::move(msgs[i]));
    msgs = std::move(compacted);
}

Agent::Agent(bool is_subagent)
{
    if (is_subagent)
    {
        m_isSubagent = true;
        m_max_turns = 20;
        m_system_prompt = msg::get_system_prompt("subagent_system_prompt.json");
    }

    else
    {
        m_isSubagent = false;
        m_max_turns = 200;
        m_system_prompt = msg::get_system_prompt("system_prompt.json");
    }
}

void Agent::add_client(const LLMClient& client)
{
    m_clients.push_back(client);
}

bool Agent::switch_client(int index)
{
    if (index >= 0 && index < m_clients.size())
    {
        m_current_client = index;
        return true;
    }
    return false;
}

// 从 json 文件加载 LLM 配置:configs 逐条建成 LLMClient,use 指定启用第几条(从 1 开始)。
// 只做取值,不做字段校验;配置写错了就让它请求失败暴露出来。
bool Agent::load_config(const std::string& path)
{
    std::ifstream f(encoding::to_path(path));
    if (!f.is_open())
        return false;

    json j = json::parse(f, nullptr, false);
    if (j.is_discarded())
        return false;

    m_clients.clear();
    for (const auto& c : j["configs"])
    {
        LLMClient client;

        // 缺省值以 config.hpp 里的为准，这里只覆盖配置文件里写了的
        client.config.context_length = c.value("context_length", 128) * 1024;  // 配置里单位是 K
        client.config.compaction_threshold =
            c.value("compaction_threshold", client.config.compaction_threshold);
        client.config.protocol = c.value("protocol", std::string("OpenAI"));
        client.config.stream = c.value("stream", false);

        // 这两个是"没写就不发这个字段"，不能拿 0 当缺省，所以用 optional
        if (c.contains("temperature") && c["temperature"].is_number())
            client.config.temperature = c["temperature"].get<float>();
        if (c.contains("max_tokens") && c["max_tokens"].is_number_integer())
            client.config.max_tokens = c["max_tokens"].get<int>();

        // 去掉尾部斜杠，免得后面拼出 //chat/completions
        std::string base_url = c.value("base_url", "");
        while (!base_url.empty() && base_url.back() == '/')
            base_url.pop_back();
        client.config.base_url = std::move(base_url);

        client.config.model = c.value("model", "");
        client.config.api_key = c.value("api_key", "");
        m_clients.push_back(std::move(client));
    }

    // use 从 1 开始,没写就用第 1 条;越界由 switch_client 返回 false
    return switch_client(j.value("use", 1) - 1);
}

std::string Agent::run(const std::string& user_input)
{
    if (m_clients.empty())
        return "当前无可用代理";

    // 系统提示词统一从 message 模块取,只在开头插一次
    if (m_msgs.empty() || m_msgs.front().role != Role::System)
    {
        if (!m_system_prompt)
            return "读取系统提示词失败";
        m_msgs.insert(m_msgs.begin(), *m_system_prompt);
    }

    // 用户这句话先进上下文,再开始跑
    m_msgs.push_back(msg::make_text_message(Role::User, user_input));

    // 工具声明转成与协议无关的领域类型，Agent 不认识任何线格式
    const std::vector<adapter::ToolSpec> tool_specs =
        adapter::tools_from_schema(Tools::instance().schema());

    int cnt = 0;
    while (cnt++ < m_max_turns)
    {
        // 0) 压缩上下文
        if (m_clients[m_current_client].needCompaction)
        {
            compact_context(m_msgs);
            m_clients[m_current_client].needCompaction = false;
        }

        // 1) 组装请求。messages 直接指向上下文，不拷贝
        adapter::ChatRequest req;
        req.messages = &m_msgs;
        if (!tool_specs.empty())
            req.tools = &tool_specs;

        // 2) 发请求，拿回归一化后的 assistant 消息
        auto reply = m_clients[m_current_client].chat(req);
        if (!reply)
        {
            if (m_debuger)
                m_debuger(json{{"error", reply.detail}, {"stage", "chat"}});

            return "代理请求失败: " + reply.detail;
        }

        // 3) assistant 消息(含 tool_calls)先进历史,标准要求如此。
        //    calls 和文本先拷出来:下面往 m_msgs 里塞 tool 结果会让 assistant 的引用失效
        msg::Message assistant = std::move(reply.value.message);
        const std::vector<msg::ToolCall> calls = assistant.tool_calls;
        const std::string assistant_text = assistant.text;
        m_msgs.push_back(std::move(assistant));

        // 4) 没有工具调用,任务结束
        if (calls.empty())
        {
            return assistant_text;
        }

        // 5) 每个 tool_call 回一条 role=tool 消息,id 一一对应
        for (const auto& tc : calls)
        {
            msg::Message tool_msg = msg::make_text_message(
                Role::Tool, Tools::instance().execute(tc.name, tc.arguments));
            tool_msg.tool_call_id = tc.id;
            m_msgs.push_back(std::move(tool_msg));
        }

        if (m_reporter)
            m_reporter(assistant_text);  // 汇报进度
    }
    return "未在规定次数内完成任务";
}

// 用文件里的对话替换当前上下文。
// system 提示词以本 agent 自己的为准:文件里存的旧 system 直接丢掉,换成当前这条。
bool Agent::load_context(const std::string& path)
{
    auto loaded = msg::load_conversation_history(path);
    if (!loaded)
        return false;

    std::vector<msg::Message> msgs;
    msgs.reserve(loaded->size() + 1);
    if (m_system_prompt)
        msgs.push_back(*m_system_prompt);
    for (auto& m : *loaded)
    {
        if (m.role == Role::System)
            continue;
        msgs.push_back(std::move(m));
    }

    m_msgs = std::move(msgs);
    return true;
}

// 把当前上下文写到文件(含首条 system)
bool Agent::save_context(const std::string& path)
{
    return msg::save_conversation_history(m_msgs, path);
}

std::vector<std::string> Agent::client_names() const
{
    std::vector<std::string> names;
    names.reserve(m_clients.size());
    for (const auto& c : m_clients)
    {
        names.push_back(c.config.model);
    }
    return names;
}