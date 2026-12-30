#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/result.hpp"
#include "index/file_index.hpp"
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

    Agent();
    ~Agent() = default;

    const LLMClient& current_client() const
    {
        return m_clients[m_current_client];
    }
    int client_count() const
    {
        return static_cast<int>(m_clients.size());
    }

    // 系统提示词全进程一份,静态存。main 里直接 Agent::set_system_prompt(...)
    static void set_system_prompt(std::string text)
    {
        s_system_prompt = std::move(text);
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

    // 思考过程增量回调
    void set_reasoningDelta(const std::function<void(const std::string&)>& delta)
    {
        m_reasoningDelta = delta;
    }

    void set_reasoning(const std::function<void(void)>& reasoning)
    {
        m_reasoning = reasoning;
    }

    void set_compacting(std::function<void(void)>& compacting)
    {
        m_compacting = compacting;
    }

    void set_executing(std::function<void(void)>& executing)
    {
        m_executing = executing;
    }

    // ---------- 工具运行时配置 ----------
    // 两个外部模型不设就跟随当前对话客户端。识图 / 生图常要换模型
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

    // ---------- 工作目录 ----------
    // 设好之后 <dir>/.spriteAgent/index.db 就是模型能看到的全部世界:
    // 图片工具只认索引 id,内部拼绝对路径。打开失败返回失败,
    // 此时索引不可用,图片工具报错,对话照跑
    Result<bool> set_workspace(const std::string& dir);

    void reset_workspace()
    {
        m_workspace.clear();
        m_index.reset();
    }

    const std::string& workspace() const
    {
        return m_workspace;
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
        m_cancelled.store(true);
    }

   private:
    bool needCompaction();
    // 上下文压缩:system 保留,按轮次 / 工具调用次数 / 全压三种策略之一,
    void compact_context(std::vector<msg::Message>& msgs);

    // 重建工具表:全部内置工具 + MCP 当前快照。
    // 整表重建而不是增量增删,server 停用后它的工具自然消失
    void refresh_tools();

    // 每轮 run 开始时造一份工具环境
    ToolContext make_tool_context();

    std::function<void(const std::string&)> m_reasoningDelta;  // 思考过程
    std::function<void(void)> m_reasoning;                     // 思考中
    std::function<void(void)> m_compacting;                    // 压缩中
    std::function<void(void)> m_executing;                     // 执行中

    int m_usage = 0;
    int m_current_client = 0;
    static std::string s_system_prompt;  // 提示词全进程一份
    std::vector<LLMClient> m_clients;
    std::vector<msg::Message> m_msgs;  // 对话上下文
    bool m_turn_ok = false;            // 上一轮是否收敛,run 开头置 false

    Tools m_tools;
    ToolInfos m_tool_infos;  // get_tools() 的结果,refresh 时算一次

    // ---------- 工具运行时配置 ----------
    // 两个外部模型的覆盖值。nullopt = 跟随当前对话客户端
    std::optional<LLMClient> m_vision_client;
    std::optional<LLMClient> m_image_gen_client;

    // 交互回调。不设 = 当前环境不支持交互
    AskHandler m_ask;
    SummaryHandler m_summary;

    // 工作目录索引
    std::string m_workspace;
    std::unique_ptr<file_index::FileIndex> m_index;

    // 取消标志。stop() 从别的线程写,run 循环在读
    std::atomic<bool> m_cancelled{false};
};
