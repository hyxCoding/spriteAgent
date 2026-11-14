#include <exception>
#include <fstream>
#include <iostream>
#include <utility>

#include "agent.hpp"
#include "command/command.hpp"
#include "common/encoding.hpp"
#include "common/str_util.hpp"
#include "config.hpp"
#include "json.hpp"
#include "llm_client.hpp"
#include "mcp/mcp_registry.hpp"
#include "message/message.hpp"

int main()
{
    encoding::setup_console();  // 控制台输入/输出代码页统一成 UTF-8

    Agent agent;

    if (!agent.load_config("config.json"))
    {
        std::cout << "大模型配置错误";
        return 0;
    }

    std::vector<nlohmann::json> logs;
    agent.set_debuger([&logs](const nlohmann::json& j) { logs.push_back(j); });

    agent.set_reporter(
        [](const std::string& str)
        {
            if (!str.empty())
            {
                std::cout << "[过程]" << str << std::endl;
            }
        });

    // 三个外部模型默认都跟随当前对话客户端,不用显式设。想让识图 / 生图走别的模型
    // (视觉模型、绘图模型常常和对话模型不是同一个),单独 set 一个即可。
    // 这里原来直接取 clients()[4],客户端不足 5 条就越界,顺手补个兜底
    if (agent.client_count() > 4)
    {
        agent.set_image_gen_client(agent.clients()[4]);
    }

    // MCP 工具现在直接进 Agent 自己的工具表(见 Agent::refresh_tools),
    // 不再需要往 Agent 上装分派钩子。文件不存在 = 没配 MCP,是正常状态;
    // 只有内容坏了才提示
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
            auto reply = agent.run(input);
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
