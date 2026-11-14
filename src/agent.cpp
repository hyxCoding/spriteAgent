#include "agent.hpp"

#include <fstream>
#include <utility>

#include "adapter/adapter.hpp"
#include "encoding.hpp"
#include "json_util.hpp"
#include "mcp/mcp_registry.hpp"
#include "message/message.hpp"
#include "str_util.hpp"
#include "tools/tools.hpp"

using json = nlohmann::json;

namespace
{

// 子代理最多套几层。0 是主代理,所以 1 表示"主代理能开子代理,子代理不能再开"。
// 子代理的 Tools 表里本来就没有 spawn_subagent,这层判断只是防外部拼装
constexpr int kMaxSubagentDepth = 1;

// 摘要输入的单条截断。UTF-8 安全截断只有 encoding::clip_utf8 一份实现,
// 这里只负责在真截断时补个省略号
std::string clip_mark(const std::string& s, std::size_t n)
{
    return s.size() <= n ? s : encoding::clip_utf8(s, n) + "...";
}

}  // namespace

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
            body += " [调用工具 " + tc.name + " 参数 " + clip_mark(tc.arguments, 300) + "]";
        }
        if (body.empty())
            continue;  // 只有 tool_calls 没文字的,前面已经拼进去了;真空的就跳过
        lines.push_back(std::string(msg::role_to_string(m.role)) + ": "
                        + clip_mark(body, kMaxMsgChars));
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

    // 工具表按受众建好。子代理那份天然不含 spawn_subagent,
    // 所以"不许套娃"不再需要运行期判断
    refresh_tools();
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

        // 先把整份配置收进容器,再把下面显式消费的字段摘掉 —— 剩下的就是"我们不认识、
        // 但要原样发出去"的可选字段。它们和必填字段在 config.json 里是同级的,不额外套一层。
        // 摘漏一个不会静默出错:那个字段会和请求体自带字段重名,被 Wire 的重名检查拦住
        client.config.extra_body = c;
        static const char* kConsumed[] = {
            "base_url",
            "model",
            "api_key",
            "protocol",
            "context_length",
            "compaction_threshold",
            "image_gen_return_kind",
            "stream",
        };
        for (const char* key : kConsumed)
            client.config.extra_body.erase(key);

        // 缺省值以 config.hpp 里的为准，这里只覆盖配置文件里写了的
        client.config.context_length = c.value("context_length", 128) * 1024;  // 配置里单位是 K
        client.config.compaction_threshold =
            c.value("compaction_threshold", client.config.compaction_threshold);
        client.config.protocol = c.value("protocol", client.config.protocol);

        client.config.image_gen_return_kind =
            c.value("image_gen_return_kind", client.config.image_gen_return_kind);

        client.config.stream = c.value("stream", false);

        // 去掉尾部斜杠，免得后面拼出 //chat/completions
        client.config.base_url = str::rstrip(c.value("base_url", std::string()), '/');

        client.config.model = c.value("model", "");
        client.config.api_key = c.value("api_key", "");
        m_clients.push_back(std::move(client));
    }

    // use 从 1 开始,没写就用第 1 条;越界由 switch_client 返回 false
    return switch_client(j.value("use", 1) - 1);
}

void Agent::refresh_tools()
{
    m_tools.clear();

    // 内置模板是全局共享的 const 数据,这里只是把 shared_ptr 拷进表里,
    // 不复制任何 std::function
    for (const auto& e : builtin_templates())
        m_tools.add(e);

    // MCP 工具和内置工具进同一张表。revision 没变时 tool_entries() 返回缓存,
    // 变了才重建那一批(可能连网,所以只在建表时调,不要放进工具循环)
    for (const auto& e : mcp::McpRegistry::instance().tool_entries())
        m_tools.add(e);

    // 只有主代理能开子代理。子代理的表里根本没有这个工具,
    // 于是"不许套娃"从"运行时按受众过滤"变成了"构造期就不放"
    if (!m_isSubagent)
        m_tools.add(make_spawn_entry());

    m_tool_infos = m_tools.get_tools();
    m_mcp_revision = mcp::McpRegistry::instance().revision();
}

std::shared_ptr<const ToolEntry> Agent::make_spawn_entry()
{
    auto e = std::make_shared<ToolEntry>();
    e->name = "spawn_subagent";
    e->description =
        "启动一个子代理独立完成一项子任务,阻塞等待它跑完后返回结果文本。"
        "子代理看不到当前对话,任务描述必须自包含(背景、要求、期望产出)";
    e->parameters = make_schema(
        R"({"type":"object","properties":{"task":{"type":"string","description":"交给子代理的完整任务描述,需包含足够上下文和明确的期望产出"}},"required":["task"]})");

    // 捕获 this。共享模板不能捕获某个具体 Agent,所以这个工具由 Agent
    // 自己注册 —— 顺带让每个 Agent 可以有一套自己的子代理策略
    e->fn = [this](const std::string& argument, ToolContext& ctx)
    { return run_subagent(argument, ctx); };

    return e;
}

ToolResult Agent::run_subagent(const std::string& argument, ToolContext& ctx)
{
    json j;
    if (!json_util::as_object(argument, j))
        return tool_fail("参数不是合法 JSON");

    std::string task;
    if (!json_util::get_str(j, "task", task))
        return tool_fail("缺少字符串字段 task");

    if (task.empty())
    {
        return tool_fail("task 不能为空");
    }

    // 子代理的表里没有这个工具,正常路径到不了这里。
    // 保留这层是因为 Tools 可以被外部拼装,防御性留一道
    if (ctx.depth >= kMaxSubagentDepth)
    {
        return tool_fail("子代理不能再启动子代理(当前嵌套深度 " + std::to_string(ctx.depth) + ")");
    }

    Agent sub(/*is_subagent=*/true);
    sub.add_client(ctx.subagent_client);
    sub.set_tool_depth(ctx.depth + 1);

    const std::string result = sub.run(task);  // 阻塞到子代理跑完
    if (result.empty())
    {
        return tool_fail("子代理没有返回内容");
    }
    return tool_ok(result);
}

ToolContext Agent::make_tool_context()
{
    ToolContext ctx;

    // 三个外部模型默认跟随当前对话客户端。set_* 过的用覆盖值。
    // 以前是 Tools 单例里 set_provider([&agent]{ return agent.current_client(); }),
    // 等于让全局对象持有对栈上 Agent 的引用
    const LLMClient current = current_client();
    ctx.subagent_client = m_subagent_client.value_or(current);
    ctx.vision_client = m_vision_client.value_or(current);
    ctx.image_gen_client = m_image_gen_client.value_or(current);

    ctx.depth = m_tool_depth;
    ctx.cancelled = &m_cancelled;

    return ctx;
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

    // MCP 工具集变了才重建工具表。正常情况下这里就是一次 uint64 比较 ——
    // 不要在工具循环里查 revision,那会反复问注册表
    if (m_mcp_revision != mcp::McpRegistry::instance().revision())
        refresh_tools();

    // 工具环境一份,整轮复用。子代理会自己再造一份(depth + 1),
    // 不共享 —— 否则嵌套时两边会互相覆盖
    ToolContext tool_ctx = make_tool_context();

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
        if (!m_tool_infos.empty())
            req.tools = &m_tool_infos;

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
            // 失败统一在这里补 "错误:" 前缀。以前这个前缀散在 69 处各拼一遍,
            // 工具想表达"我失败了"只能靠改自己的返回值文本
            const ToolResult r = m_tools.execute(tc.name, tc.arguments, tool_ctx);
            msg::Message tool_msg =
                msg::make_text_message(Role::Tool, r ? r.value : "错误:" + r.detail);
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