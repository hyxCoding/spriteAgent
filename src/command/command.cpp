#include "command/command.hpp"

#include <functional>
#include <iostream>
#include <map>
#include <string>

#include "agent.hpp"
#include "common/str_util.hpp"
#include "mcp/mcp_registry.hpp"

namespace
{

// rest 是命令名之后的整行剩余内容(已去掉首尾空白),路径类命令直接拿它当地址
using Handler = std::function<Command::Result(Agent&, const std::string& rest)>;

// 纯数字转 int,非法(空串/含非数字/超大)返回 0
int to_id(const std::string& s)
{
    if (s.empty() || s.size() > 9)
        return 0;
    int v = 0;
    for (const char c : s)
    {
        if (c < '0' || c > '9')
            return 0;
        v = v * 10 + (c - '0');
    }
    return v;
}

Command::Result do_help(Agent&, const std::string&)
{
    std::cout << "可用命令:\n"
                 "  /help                             显示这份帮助\n"
                 "  /list                             列出全部模型及序号\n"
                 "  /switch_model <序号>              切换模型\n"
                 "  /switch_conversation <文件地址>   读取文件里的对话,替换当前上下文\n"
                 "  /save_conversation <文件地址>     把当前上下文写到文件\n"
                 "  /clear_context                    清空上下文\n"
                 "  /mcp                              查看 MCP server 状态和工具数\n"
                 "  /mcp reload                       重载 mcp.json\n"
                 "  /mcp tools                        列出已注入的 MCP 工具名\n"
                 "  /mcp enable|disable <名字>        启用 / 停用某个 MCP server\n"
                 "  /exit                             退出\n";
    return Command::Result::Handled;
}

Command::Result do_list(Agent& agent, const std::string&)
{
    const auto names = agent.client_names();
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        std::cout << i + 1 << ". " << names[i] << "\n";
    }
    return Command::Result::Handled;
}

Command::Result do_switch_model(Agent& agent, const std::string& rest)
{
    if (rest.empty())
    {  // 没给序号:只列清单,不切换
        std::cout << "用法: /switch_model <序号>\n";
        return do_list(agent, rest);
    }

    const int id = to_id(rest);
    if (id < 1 || id > agent.client_count())
    {
        std::cout << "序号无效,可选范围 1-" << agent.client_count() << "\n";
        return Command::Result::Handled;
    }

    agent.switch_client(id - 1);
    // 模型名只留最后一段,去掉 deepseek-ai/ 这类厂商前缀
    std::cout << "模型已经切换为 " << str::after_last_slash(agent.current_client().config.model)
              << "\n";
    return Command::Result::Handled;
}

Command::Result do_switch_conversation(Agent& agent, const std::string& rest)
{
    if (rest.empty())
    {
        std::cout << "用法: /switch_conversation <文件地址>\n";
        return Command::Result::Handled;
    }
    if (!agent.load_context(rest))
    {
        std::cout << "加载对话失败: " << rest << "\n";
        return Command::Result::Handled;
    }
    std::cout << "已加载对话: " << rest << "\n";
    return Command::Result::Handled;
}

Command::Result do_save_conversation(Agent& agent, const std::string& rest)
{
    if (rest.empty())
    {
        std::cout << "用法: /save_conversation <文件地址>\n";
        return Command::Result::Handled;
    }
    if (!agent.save_context(rest))
    {
        std::cout << "保存对话失败: " << rest << "\n";
        return Command::Result::Handled;
    }
    std::cout << "对话已保存到: " << rest << "\n";
    return Command::Result::Handled;
}

Command::Result do_clear_context(Agent& agent, const std::string&)
{
    agent.clear_context();
    std::cout << "上下文已清空\n";
    return Command::Result::Handled;
}

// /mcp 系列。四个子命令共用这一个入口,和 Command::handle 的"整行剩余"约定一致
Command::Result do_mcp(Agent&, const std::string& rest)
{
    mcp::McpRegistry& reg = mcp::McpRegistry::instance();

    if (rest.empty() || rest == "list")
    {
        // 先取一次快照:它会把 Idle 的 server 连上,状态和工具数才是真的。
        // 连不上只会标 Failed,不会卡住(失败隔离在 registry 里)
        reg.snapshot();

        const auto names = reg.names();
        if (names.empty())
        {
            std::cout << "没有配置 MCP server(mcp.json 不存在或 mcpServers 为空)\n";
            return Command::Result::Handled;
        }

        for (const auto& n : names)
        {
            std::cout << n << "  [" << mcp::to_string(reg.state(n)) << "]  工具 "
                      << reg.tool_count(n) << " 个";

            const std::string err = reg.last_error(n);
            if (!err.empty())
                std::cout << "  " << err;
            std::cout << "\n";
        }
        return Command::Result::Handled;
    }

    if (rest == "reload")
    {
        if (!reg.reload())
        {
            std::cout << "重载 MCP 配置失败: " << reg.load_error() << "\n";
            return Command::Result::Handled;
        }
        std::cout << "已重载 MCP 配置,当前 " << reg.snapshot().size() << " 个 MCP 工具\n";
        return Command::Result::Handled;
    }

    if (rest == "tools")
    {
        const auto& tools = reg.snapshot();
        if (tools.empty())
        {
            std::cout << "当前没有可用的 MCP 工具\n";
            return Command::Result::Handled;
        }
        for (const auto& t : tools)
            std::cout << t.name << "\n";
        return Command::Result::Handled;
    }

    // enable / disable <名字>:命令名之后那一段就是 server 名
    const auto take_name = [&rest](const char* prefix, std::string& name) -> bool
    {
        const std::string p(prefix);
        if (rest.rfind(p, 0) != 0)
            return false;
        name = rest.substr(p.size());
        return true;
    };

    std::string name;
    if (take_name("enable ", name))
    {
        if (reg.enable(name))
            std::cout << "已启用 " << name << "\n";
        else
            std::cout << "没有这个 MCP server: " << name << "\n";
        return Command::Result::Handled;
    }
    if (take_name("disable ", name))
    {
        if (reg.disable(name))
            std::cout << "已停用 " << name << "\n";
        else
            std::cout << "没有这个 MCP server: " << name << "\n";
        return Command::Result::Handled;
    }

    std::cout << "用法: /mcp [list|reload|tools|enable <名字>|disable <名字>]\n";
    return Command::Result::Handled;
}

Command::Result do_exit(Agent&, const std::string&)
{
    return Command::Result::Exit;
}

}  // namespace

Command::Result Command::handle(const std::string& input, Agent& agent)
{
    // 命令必须以 '/' 开头(前面允许有空白),否则不是命令
    const std::size_t head = input.find_first_not_of(" \t\r\n");
    if (head == std::string::npos || input[head] != '/')
        return Result::NotCommand;

    // 命令名到第一个空白为止
    std::size_t name_end = input.find_first_of(" \t\r\n", head);
    if (name_end == std::string::npos)
        name_end = input.size();
    const std::string name = input.substr(head, name_end - head);

    // 命令名之后的整行剩余内容就是参数。路径可能含空格,所以不按空白切
    std::string rest;
    const std::size_t arg_begin = input.find_first_not_of(" \t\r\n", name_end);
    if (arg_begin != std::string::npos)
    {
        const std::size_t arg_end = input.find_last_not_of(" \t\r\n");
        rest = input.substr(arg_begin, arg_end - arg_begin + 1);
    }

    static const std::map<std::string, Handler> table = {
        {"/help", do_help},
        {"/list", do_list},
        {"/switch_model", do_switch_model},
        {"/switch_conversation", do_switch_conversation},
        {"/save_conversation", do_save_conversation},
        {"/clear_context", do_clear_context},
        {"/mcp", do_mcp},
        {"/exit", do_exit},
    };

    const auto it = table.find(name);
    if (it == table.end())
    {  // 以 '/' 开头但表里没有:当未知命令,别发给模型
        std::cout << "未知命令: " << name << ",输入 /help 查看可用命令\n";
        return Result::Handled;
    }

    return it->second(agent, rest);
}
