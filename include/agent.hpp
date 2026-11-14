#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <json_fwd.hpp>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "llm_client.hpp"
#include "message/msg_base.hpp"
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

    // ---------- 工具运行时配置 ----------
    // 三个外部模型不设就跟随当前对话客户端。识图 / 生图 / 子代理常常要换模型,
    // 这时候单独 set 一个。以前这是挂在 Tools 单例上的钩子,会捕获栈上的 Agent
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

    // 子代理嵌套深度:主代理 0,spawn_subagent 造出来的子代理是 1
    void set_tool_depth(int depth)
    {
        m_tool_depth = depth;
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

    // 重建工具表:内置模板 + MCP 当前快照 + (仅主代理)spawn_subagent。
    // 整表重建而不是增量增删 —— 全是 shared_ptr 拷贝,代价可以忽略,
    // 而且 server 停用后它的工具自然消失,不需要维护反向索引
    void refresh_tools();

    // 每轮 run 开始时造一份工具环境。放在 Agent 里而不是 Tools 里,
    // 是因为 spawn_subagent 会嵌套进第二层 run,两层各有各的 Tools 实例
    ToolContext make_tool_context();

    // spawn_subagent 的定义。模板是共享的,不能捕获某个具体 Agent,
    // 所以这个工具由 Agent 构造时单独注册 —— 顺便让每个 Agent
    // 可以有自己的子代理策略(至少 client 能不同)
    std::shared_ptr<const ToolEntry> make_spawn_entry();

    // spawn_subagent 的实际执行体:解析参数、拦住嵌套、造一个子代理跑完
    ToolResult run_subagent(const std::string& argument, ToolContext& ctx);

    std::function<void(const nlohmann::json&)> m_debuger;
    std::function<void(const std::string&)> m_reporter;  // 汇报进度

    bool m_isSubagent = false;
    int m_max_turns = 200;
    int m_current_client = 0;
    std::optional<msg::Message> m_system_prompt;
    std::vector<LLMClient> m_clients;
    std::vector<msg::Message> m_msgs;  // 对话上下文

    // 工具表归 Agent 自己所有。子代理那份在构造时就不含 spawn_subagent,
    // 所以不需要"按受众过滤"这一层
    Tools m_tools;
    ToolInfos m_tool_infos;            // get_tools() 的结果,refresh 时算一次
    std::uint64_t m_mcp_revision = 0;  // 建表时 MCP 的版本号

    // ---------- 工具运行时配置 ----------
    // 三个外部模型的覆盖值。nullopt = 跟随当前对话客户端
    std::optional<LLMClient> m_subagent_client;
    std::optional<LLMClient> m_vision_client;
    std::optional<LLMClient> m_image_gen_client;

    int m_tool_depth = 0;

    // 取消标志,挂进 ToolContext 给工具看。
    // 目前还没有生产者(外部取消入口没接),恒为 false
    std::atomic<bool> m_cancelled{false};
};
