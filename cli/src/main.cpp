#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iostream>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "agent.hpp"
#include "command.hpp"
#include "common/encoding.hpp"
#include "common/log.hpp"
#include "common/str_util.hpp"
#include "config/config.hpp"
#include "db/history_db.hpp"
#include "json.hpp"
#include "llm_client.hpp"
#include "mcp/mcp_registry.hpp"
#include "prompts.hpp"
#include "term.hpp"
#include "tools/tool_context.hpp"

namespace
{

// ---------- Ctrl-C ----------
// 用 std::signal 而不是 SetConsoleCtrlHandler:CRT 会把 Ctrl-C 翻成 SIGINT,
// 处理器跑在另开的线程里,返回后回到被打断的地方 —— 两个平台行为一致。
// 处理器里只碰一个 atomic 和一次输出
std::atomic<bool> g_running{false};  // 是否正在跑一轮
Agent* g_agent = nullptr;

void on_sigint(int)
{
    // 提示符处按 Ctrl-C 就是要退出:恢复默认处理再发一次,效果等于没装过处理器
    if (g_agent == nullptr || !g_running.load())
    {
        std::signal(SIGINT, SIG_DFL);
        std::raise(SIGINT);
        return;
    }

    // 只置位。真正的退出点由 Agent 的循环和工具入口去看,
    // 信号处理器里不碰任何有状态的代码
    g_agent->stop();

    // 模型请求可能要等几十秒,不给回显用户会以为没按上。
    // 信号上下文里只有 write 是安全的,所以 Windows 之外不走 stdio
#ifdef _WIN32
    std::fputs("\n[取消] 正在停止当前轮...\n", stderr);
#else
    constexpr char msg[] = "\n[取消] 正在停止当前轮...\n";
    (void)!::write(STDERR_FILENO, msg, sizeof(msg) - 1);
#endif
}

// 标出"正在跑一轮",处理器据此决定取消还是退出。异常路径也要复位,所以用 RAII
struct RunningScope
{
    RunningScope()
    {
        g_running = true;
    }
    ~RunningScope()
    {
        g_running = false;
    }
};

// ---------- 交互工具 ----------

// 模型提问。回答原样交给模型:编号到选项的映射它自己对着 options 做,
// 这里只负责显示和读一行。回车 / EOF 返回空串,工具会当成"用户没答"
std::string ask_user(const AskRequest& req)
{
    std::cout << "\n" << cli::term::yellow("[询问] ") << req.question << "\n";
    for (std::size_t i = 0; i < req.options.size(); ++i)
    {
        std::cout << "  " << i + 1 << ") " << req.options[i] << "\n";
    }

    std::cout << cli::term::bold("回答: ") << std::flush;
    std::string line;
    if (!encoding::read_line(line))
        return {};
    return line;
}

// 阶段总结:上下两条暗线把正文框住,多行正文才看得出边界
void show_summary(const std::string& body)
{
    std::cout << "\n"
              << cli::term::dim("--- 阶段总结 " + std::string(28, '-')) << "\n"
              << body << "\n"
              << cli::term::dim(std::string(41, '-')) << "\n";
}

}  // namespace

int main()
{
    encoding::setup_console();  // 控制台输入/输出代码页统一成 UTF-8
    cli::term::init();          // 开启控制台 ANSI 颜色支持

    // 核心层的诊断统一走 sink。这里接到 stderr,和改造前逐条 std::cerr 的输出一致:
    // 消息自带 [标签],sink 只负责补换行
    logging::set_sink([](logging::Level, const std::string& msg) { std::cerr << msg << "\n"; });

    std::cout << "[版本] v0.1.0-alpha.1\n";
    // ---- 配置:读文件和顶层切分在 config 模块,核心层只收 set ----
    const config::ConfigPaths paths;
    config::ConfigReport report;
    config::AppConfig cfg;

    // 配置是手写的,字段类型写错时 from_json 可能抛;这里兜一次,别让进程 abort
    try
    {
        cfg = config::load_config(paths, report);
    }
    catch (const std::exception& e)
    {
        std::cerr << "配置解析失败: " << e.what() << "\n";
        return 1;
    }

    for (const auto& w : report.warnings)
        std::cout << cli::term::yellow("[配置] ") << w << "\n";

    if (!report.ok)
    {
        std::cerr << cli::term::red("配置错误: ") << report.error << "\n";
        return 1;
    }

    Agent agent;
    mcp::McpRegistry& registry = mcp::McpRegistry::instance();
    config::apply(cfg, agent, registry);

    // 处理器要能碰到 agent,所以先挂指针再装处理器。晚于此的 Ctrl-C 一律当退出
    g_agent = &agent;
    std::signal(SIGINT, on_sigint);

    // 会话库。打不开就退化成不落库 —— 存储问题不该挡住对话
    db::HistoryDb history;
    std::int64_t session = 0;  // 0 = 还没有会话,第一轮提交时创建
    if (auto r = history.open("agent.db"); !r)
        std::cerr << cli::term::red("[数据库] ") << "打开失败,本次不落库: " << r.detail << "\n";

    // 命令层要改会话,所以把库和当前 id 一起交出去(Env 里都是引用)
    Command::Env env{agent, history, session};

    // 装配完立刻把 server 全加载一遍:之后 enable 只是放行缓存,不用等网络。
    // 串行是刻意的 —— 并发要额外解决 Entry 地址稳定和锁,收益只有启动这几秒
    if (!cfg.servers.empty())
    {
        std::size_t ok = 0;
        for (const auto& s : registry.list())
        {
            if (s.enabled)
            {
                std::cout << "正在加载 " << s.name << std::flush;
                if (registry.load(s.name))
                {
                    ++ok;
                    std::cout << " -> " << cli::term::green("加载成功") << "\n";
                }
                else
                {
                    std::cout << " -> " << cli::term::red("加载失败") << "\n";
                }
            }
        }

        std::cout << "完成 " << ok << "/" << cfg.servers.size() << ",用 /mcp 看详情\n";
    }

    // 系统提示词硬编码在 cli/prompts.hpp,不走配置文件
    Agent::set_system_prompt(cli::prompts::kSystem);

    // 交互工具:模型要问用户、或要汇报阶段总结时走这两个
    agent.set_ask_handler(ask_user);
    agent.set_summary_handler(show_summary);

    // 思考过程:边生成边显示。SSE 分块会把多字节字符切开,攒够一个完整字符才输出,
    // 半截留在 pending 里等下一段 —— 直接打出去控制台上就是乱码
    std::string pending;
    bool reasoning_open = false;  // 是否正处在 [思考] 那一段里,用来只打一次前缀
    agent.set_reasoningDelta(
        [&pending, &reasoning_open](const std::string& delta)
        {
            pending += delta;

            std::string ready = pending;
            encoding::trim_utf8_tail(ready);  // 砍掉尾部不完整的字符
            if (ready.empty())
                return;

            if (!reasoning_open)
            {
                std::cout << "\n" << cli::term::gray("[思考]") << "\n" << std::flush;
                reasoning_open = true;
            }
            std::cout << cli::term::gray(ready) << std::flush;  // 不 flush 的话重定向时完全不实时
            pending.erase(0, ready.size());                     // 剩下的半截留到下一段
        });

    // 模型名只显示最后一段;每轮现取,切换后自动生效
    auto current_name = [&agent]() -> std::string
    { return str::after_last_slash(agent.current_client().config.model); };

    std::cout << "\n下面由 " << cli::term::bold(current_name()) << " 为你解决问题\n";
    const auto prompt = []() { std::cout << cli::term::cyan("你: ") << std::flush; };
    prompt();
    std::string input;

    // read_line 内部处理编码:控制台走 ReadConsoleW 直接拿 UTF-16(不经代码页),
    // 重定向走 getline + to_utf8
    while (encoding::read_line(input))
    {
        if (input.empty())
        {
            prompt();
            continue;
        }

        try
        {
            const auto cmd = Command::handle(input, env);
            if (cmd == Command::Result::Exit)
            {
                break;
            }
            if (cmd == Command::Result::Handled)
            {
                prompt();
                continue;
            }

            std::cout << "\n" << cli::term::bold(current_name()) << ":\n";

            // 每轮重置
            pending.clear();
            reasoning_open = false;

            // 失败要整轮回滚:压缩会改变上下文长度,所以留整份快照而不是记 size
            std::vector<msg::Message> before = agent.context();

            // 从这之后 Ctrl-C 是"取消这一轮",不是退出进程
            RunningScope running;
            auto reply = agent.run(input);

            if (reasoning_open)
            {
                // 思考过程结束,补换行;残留的半截也吐出去
                if (!pending.empty())
                {
                    std::cout << cli::term::gray(pending);
                    pending.clear();
                }
                std::cout << "\n";
                reasoning_open = false;
            }

            if (!reply.empty())
            {
                std::cout << "\n" << cli::term::bold("[结论]") << "\n" << reply << "\n";
            }

            // 只有正常收敛的一轮才提交;失败就回滚,库和上下文始终一致
            if (!agent.last_turn_ok())
            {
                agent.set_context(std::move(before));
            }
            else if (history.is_open())
            {
                const bool fresh = (session == 0);
                auto r = history.commit_turn(
                    session, input, reply, agent.context(), agent.usage(), agent.workspace());
                if (!r)
                {
                    std::cerr << "[数据库] 本轮未写入: " << r.detail << "\n";
                }
                else
                {
                    session = r.value;
                    // 新会话拿第一句问题当标题,不然 /sessions 里全是一排"(未命名)"。
                    // 标题只是给人看的,写失败不影响这轮已经落库的 QA
                    if (fresh)
                        (void)history.set_title(session, encoding::clip_utf8(input, 20));
                }
            }
        }
        catch (const std::exception& e)
        {
            // 兜底:编码之外的任何意外都别让进程 abort,打印出来继续下一轮
            std::cout << cli::term::red("[错误] ") << e.what() << "\n";
        }
        std::cout << "\n" << cli::term::dim(std::string(40, '-')) << "\n";
        prompt();
    }

    return 0;
}
