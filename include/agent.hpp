#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "llm_client.hpp"
#include "message/msg_base.hpp"
#include "tools/tool_context.hpp"
#include "tools/tools.hpp"

class Agent
{
   public:
    Agent(const Agent&) = delete;
    Agent& operator=(const Agent&) = delete;
    Agent(Agent&&) = delete;
    Agent& operator=(Agent&&) = delete;

    Agent(bool is_subagent = false);
    ~Agent() = default;

    const LLMClient& current_client() const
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

    // 系统提示词全进程一份,静态存。main 里直接 Agent::set_system_prompt(...)
    static void set_system_prompt(std::string text)
    {
        s_system_prompt = std::move(text);
    }

    static void set_subagent_system_prompt(std::string text)
    {
        s_subagent_system_prompt = std::move(text);
    }

    // ---------- 上下文(归 Agent 所有) ----------
    void set_context(std::vector<msg::Message>&& msgs)
    {
        m_msgs = std::move(msgs);
    }

    const std::vector<msg::Message>& context() const
    {
        return m_msgs;
    }

    void set_usage(int usage)
    {
        m_usage = usage;
    }

    int usage()
    {
        return m_usage;
    }

    void add_client(const LLMClient& client);

    // 整体替换客户端列表,当前索引归 0。装配时用(cli 层 apply)
    void set_clients(std::vector<LLMClient> clients)
    {
        m_clients = std::move(clients);
        m_current_client = 0;
    }

    // 思考过程增量回调。只有主代理挂:子代理在 run_subagent 里不传,拿不到思考过程
    void set_reasoning(const std::function<void(const std::string&)>& reasoning)
    {
        m_reasoning = reasoning;
    }

    void set_compacting(std::function<void(void)>& compacting)
    {
        m_compacting = compacting;
    }

    // ---------- 工具运行时配置 ----------
    // 三个外部模型不设就跟随当前对话客户端。识图 / 生图 / 子代理常要换模型
    void set_subagent_client(const LLMClient& client)
    {
        m_subagent_client = client;
    }
    void set_vision_client(const LLMClient& client)
    {
        m_vision_client = client;
    }
    void set_image_gen_client(const LLMClient& client)
    {
        m_image_gen_client = client;
    }

    // ---------- 工具回调 ----------
    // 不设就是"当前环境不支持",ask_user / report_summary 会直接返回失败
    void set_ask_handler(AskHandler handler)
    {
        m_ask = std::move(handler);
    }
    void set_summary_handler(SummaryHandler handler)
    {
        m_summary = std::move(handler);
    }
    // shell 命令命中"要确认"的策略时问用户。不设就是一概拒绝
    void set_shell_ask_handler(ShellAskHandler handler)
    {
        m_shell_ask = std::move(handler);
    }

    // 子代理嵌套深度:主代理 0,spawn_subagent 造出来的子代理是 1
    void set_tool_depth(int depth)
    {
        m_tool_depth = depth;
    }

    bool switch_client(int index);

    // 跑一轮:用户这句话先进入上下文,再交给模型
    std::string run(const std::string& user_input);

    // 上一轮是否正常收敛。cli 层据此决定这一轮落不落库、要不要回滚上下文
    bool last_turn_ok() const
    {
        return m_turn_ok;
    }

    std::vector<std::string> client_names() const;

    const std::vector<LLMClient>& clients() const
    {
        return m_clients;
    }

    // 可以跨线程调:置位后 run 循环和工具入口都会尽快退出
    void stop()
    {
        m_cancelled->store(true);
    }

   private:
    bool needCompaction();
    // 上下文压缩:system 保留,按轮次 / 工具调用次数 / 全压三种策略之一,
    void compact_context(std::vector<msg::Message>& msgs);

    // 重建工具表:ToolRegistry 的可用内置工具 + MCP 当前快照 + (仅主代理)spawn_subagent。
    // 整表重建而不是增量增删,server 停用后它的工具自然消失
    void refresh_tools();

    // 每轮 run 开始时造一份工具环境。放在 Agent 而不是 Tools 里,
    // 因为 spawn_subagent 会嵌套进第二层 run,两层各有各的 Tools 实例
    ToolContext make_tool_context();

    // spawn_subagent 的模板是共享的,不能捕获某个具体 Agent,
    // 所以由 Agent 构造时单独注册
    std::shared_ptr<const ToolEntry> make_spawn_entry();

    // spawn_subagent 的执行体:解析参数、拦住嵌套、造一个子代理跑完
    ToolResult run_subagent(const std::string& argument, ToolContext& ctx);

    std::function<void(const std::string&)> m_reasoning;  // 思考过程,只给主代理用
    std::function<void(void)> m_compacting;               // 压缩时callback

    bool m_isSubagent = false;
    int m_usage;
    int m_max_turns;
    int m_current_client = 0;
    // 提示词全进程一份,放静态成员:子代理不用再单独注入
    static std::string s_system_prompt;
    static std::string s_subagent_system_prompt;
    std::vector<LLMClient> m_clients;
    std::vector<msg::Message> m_msgs;  // 对话上下文
    bool m_turn_ok = false;            // 上一轮是否收敛,run 开头置 false

    // 工具表归 Agent 自己所有。子代理那份构造时就不含 spawn_subagent
    Tools m_tools;
    ToolInfos m_tool_infos;  // get_tools() 的结果,refresh 时算一次

    // ---------- 工具运行时配置 ----------
    // 三个外部模型的覆盖值。nullopt = 跟随当前对话客户端
    std::optional<LLMClient> m_subagent_client;
    std::optional<LLMClient> m_vision_client;
    std::optional<LLMClient> m_image_gen_client;

    // 交互回调。子代理在 run_subagent 里从父代理继承,所以两层都能问用户
    AskHandler m_ask;
    SummaryHandler m_summary;
    ShellAskHandler m_shell_ask;

    int m_tool_depth = 0;

    // 取消标志。用 shared_ptr 让子代理共用父代理这一份(atomic 不可拷贝),
    // 内容仍是 atomic —— stop() 从别的线程写,run 循环在读
    std::shared_ptr<std::atomic<bool>> m_cancelled = std::make_shared<std::atomic<bool>>(false);
};
