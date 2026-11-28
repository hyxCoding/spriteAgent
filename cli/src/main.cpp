#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>

#include "agent.hpp"
#include "command.hpp"
#include "common/encoding.hpp"
#include "common/log.hpp"
#include "common/str_util.hpp"
#include "config.hpp"
#include "db/history_db.hpp"
#include "json.hpp"
#include "llm_client.hpp"
#include "mcp/mcp_registry.hpp"
#include "prompts.hpp"

int main()
{
    encoding::setup_console();  // 控制台输入/输出代码页统一成 UTF-8

    // 核心层的诊断统一走 sink。这里接到 stderr,和改造前逐条 std::cerr 的输出一致:
    // 消息自带 [标签],sink 只负责补换行
    logging::set_sink([](logging::Level, const std::string& msg) { std::cerr << msg << "\n"; });

    // ---- 配置:读文件和顶层切分都在 cli 层,核心层只收 set ----
    const cli::ConfigPaths paths;
    cli::ConfigReport report;
    cli::AppConfig cfg;

    // 配置是手写的,字段类型写错时 from_json 可能抛;这里兜一次,别让进程 abort
    try
    {
        cfg = cli::load_config(paths, report);
    }
    catch (const std::exception& e)
    {
        std::cerr << "配置解析失败: " << e.what() << "\n";
        return 1;
    }

    for (const auto& w : report.warnings)
        std::cout << "[配置] " << w << "\n";

    if (!report.ok)
    {
        std::cerr << "配置错误: " << report.error << "\n";
        return 1;
    }

    Agent agent;
    mcp::McpRegistry& registry = mcp::McpRegistry::instance();
    cli::apply(cfg, agent, registry);

    // 会话库。打不开就退化成不落库 —— 存储问题不该挡住对话
    db::HistoryDb history;
    std::int64_t session = 0;  // 0 = 还没有会话,第一轮提交时创建
    if (auto r = history.open("agent.db"); !r)
        std::cerr << "[数据库] 打开失败,本次不落库: " << r.detail << "\n";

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
                std::cout << "正在加载 " << s.name;
                if (registry.load(s.name))
                {
                    ++ok;
                    std::cout << "-> 加载成功\n";
                }

                else
                {
                    std::cout << "-> 加载失败\n";
                }
            }
        }

        std::cout << "完成 " << ok << "/" << cfg.servers.size() << ",用 /mcp 看详情\n";
    }

    // 系统提示词硬编码在 cli/prompts.hpp,不走配置文件
    Agent::set_system_prompt(cli::prompts::kSystem);
    Agent::set_subagent_system_prompt(cli::prompts::kSubagent);

    // 思考过程:边生成边显示。SSE 分块会把多字节字符切开,攒够一个完整字符才输出,
    // 半截留在 pending 里等下一段 —— 直接打出去控制台上就是乱码
    std::string pending;
    bool reasoning_open = false;  // 是否正处在 [思考] 那一段里,用来只打一次前缀
    agent.set_reasoning(
        [&pending, &reasoning_open](const std::string& delta)
        {
            pending += delta;

            std::string ready = pending;
            encoding::trim_utf8_tail(ready);  // 砍掉尾部不完整的字符
            if (ready.empty())
                return;

            if (!reasoning_open)
            {
                std::cout << "[思考]" << std::flush;
                reasoning_open = true;
            }
            std::cout << ready << std::flush;  // 不 flush 的话重定向时完全不实时
            pending.erase(0, ready.size());    // 剩下的半截留到下一段
        });

    // 模型名只显示最后一段;每轮现取,切换后自动生效
    auto current_name = [&agent]() -> std::string
    { return str::after_last_slash(agent.current_client().config.model); };

    std::cout << "下面由 " << current_name() << " 为你解决问题\n";

    std::cout << "你: ";
    std::string input;

    // read_line 内部处理编码:控制台走 ReadConsoleW 直接拿 UTF-16(不经代码页),
    // 重定向走 getline + to_utf8
    while (encoding::read_line(input))
    {
        if (input.empty())
        {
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
                std::cout << "你: ";
                continue;
            }

            std::cout << current_name() << ":\n";

            // 每轮重置
            pending.clear();
            reasoning_open = false;

            // 失败要整轮回滚:压缩会改变上下文长度,所以留整份快照而不是记 size
            std::vector<msg::Message> before = agent.context();

            auto reply = agent.run(input);

            if (reasoning_open)
            {
                // 思考过程结束,补换行;残留的半截也吐出去
                if (!pending.empty())
                {
                    std::cout << pending;
                    pending.clear();
                }
                std::cout << "\n";
                reasoning_open = false;
            }

            if (!reply.empty())
            {
                std::cout << "[结论]" << reply << "\n";
            }

            // 只有正常收敛的一轮才提交;失败就回滚,库和上下文始终一致
            if (!agent.last_turn_ok())
            {
                agent.set_context(std::move(before));
            }
            else if (history.is_open())
            {
                const bool fresh = (session == 0);
                auto r = history.commit_turn(session, input, reply, agent.context(), agent.usage());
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
            std::cout << "[错误] " << e.what() << "\n";
        }
        std::cout << "====================================================\n你: ";
    }

    return 0;
}
