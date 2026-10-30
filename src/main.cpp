#include <exception>
#include <fstream>
#include <iostream>
#include <utility>

#include "agent.hpp"
#include "command/command.hpp"
#include "config.hpp"
#include "encoding.hpp"
#include "json.hpp"
#include "llm_client.hpp"
#include "message/message.hpp"
#include "tools/tools.hpp"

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

    Tools::instance().set_client_provider([&agent]() { return agent.current_client(); });

    // 模型名只显示最后一段;每轮现取,切换后自动生效
    auto current_name = [&agent]() -> std::string
    {
        std::string name = agent.current_client().config.model;
        std::size_t pos = name.find_last_of('/');
        if (pos != std::string::npos)
        {
            name = name.substr(pos + 1);
        }
        return name;
    };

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
