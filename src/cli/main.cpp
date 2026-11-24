#include <exception>
#include <fstream>
#include <iostream>

#include "agent.hpp"
#include "cli/command.hpp"
#include "common/encoding.hpp"
#include "common/log.hpp"
#include "common/str_util.hpp"
#include "json.hpp"
#include "llm_client.hpp"
#include "mcp/mcp_registry.hpp"

int main()
{
    encoding::setup_console();  // 控制台输入/输出代码页统一成 UTF-8

    // 核心层的诊断统一走 sink。这里接到 stderr,和改造前逐条 std::cerr 的输出一致:
    // 消息自带 [标签],sink 只负责补换行
    logging::set_sink([](logging::Level, const std::string& msg) { std::cerr << msg << "\n"; });

    Agent agent;

    if (!agent.load_config("config.json"))
    {
        std::cout << "大模型配置错误";
        return 0;
    }

    std::vector<nlohmann::json> logs;
    agent.set_debuger([&logs](const nlohmann::json& j) { logs.push_back(j); });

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

    // 三个外部模型默认跟随当前对话客户端;识图 / 生图常要换模型,单独 set 一个。
    // 客户端不足 5 条时跳过,避免越界
    if (agent.client_count() > 4)
    {
        agent.set_image_gen_client(agent.clients()[4]);
    }

    // 文件不存在 = 没配 MCP,属正常;只有内容坏了才提示
    if (!mcp::McpRegistry::instance().load("mcp.json"))
    {
        std::cout << "[警告] " << mcp::McpRegistry::instance().load_error() << "\n";
    }
    for (const auto& w : mcp::McpRegistry::instance().warnings())
    {
        std::cout << "[MCP] " << w << "\n";
    }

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
            const auto cmd = Command::handle(input, agent);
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
        }
        catch (const std::exception& e)
        {
            // 兜底:编码之外的任何意外都别让进程 abort,打印出来继续下一轮
            std::cout << "[错误] " << e.what() << "\n";
        }
        std::cout << "====================================================\n你: ";
    }

    std::ofstream ofs("logs.json");
    for (const auto& x : logs)
    {
        ofs << x.dump(4, ' ', false) << "\n";
    }
    ofs.close();
    return 0;
}
