#include "command.hpp"

#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "agent.hpp"
#include "common/str_util.hpp"
#include "mcp/mcp_registry.hpp"
#include "tools/tool_registry.hpp"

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

// 去掉 prefix,剩下的就是名字。多打的空格顺手吃掉
bool take_name(const std::string& rest, const char* prefix, std::string& name)
{
    const std::string p(prefix);
    if (rest.rfind(p, 0) != 0)
        return false;

    name = rest.substr(p.size());
    const std::size_t head = name.find_first_not_of(" \t");
    name = (head == std::string::npos) ? std::string() : name.substr(head);
    return true;
}

Command::Result do_help(Agent&, const std::string&)
{
    std::cout << "可用命令:\n"
                 "  /?                 显示这份帮助\n"
                 "  /models            列出全部模型及序号\n"
                 "  /model <序号>      切换模型\n"
                 "  /load <文件>       读取文件里的对话,替换当前上下文\n"
                 "  /save <文件>       把当前上下文写到文件\n"
                 "  /clear             清空上下文\n"
                 "  /mcp               查看 MCP server 状态和工具数\n"
                 "  /mcp on|off <名>   启用 / 停用某个 server(不重连)\n"
                 "  /mcp reload [名]   重连并重拉工具列表,不写名字就是全部\n"
                 "  /mcp tools         列出已注入的 MCP 工具名\n"
                 "  /tools             列出内置工具及开关\n"
                 "  /tools on|off <名> 启用 / 停用某个内置工具\n"
                 "  /exit              退出\n";
    return Command::Result::Handled;
}

Command::Result do_models(Agent& agent, const std::string&)
{
    const auto names = agent.client_names();
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        std::cout << i + 1 << ". " << names[i] << "\n";
    }
    return Command::Result::Handled;
}

Command::Result do_model(Agent& agent, const std::string& rest)
{
    if (rest.empty())
    {  // 没给序号:只列清单,不切换
        std::cout << "用法: /model <序号>\n";
        return do_models(agent, rest);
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

Command::Result do_load(Agent& agent, const std::string& rest)
{
    if (rest.empty())
    {
        std::cout << "用法: /load <文件>\n";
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

Command::Result do_save(Agent& agent, const std::string& rest)
{
    if (rest.empty())
    {
        std::cout << "用法: /save <文件>\n";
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

Command::Result do_clear(Agent& agent, const std::string&)
{
    agent.clear_context();
    std::cout << "上下文已清空\n";
    return Command::Result::Handled;
}

// 从 list() 里挑一个 server。名字对不上时上层已经先报错了,这里给默认值即可
mcp::McpRegistry::Info pick(const std::vector<mcp::McpRegistry::Info>& all, const std::string& name)
{
    for (const auto& i : all)
    {
        if (i.name == name)
            return i;
    }
    return {};
}

// /mcp 系列。各子命令共用这一个入口,和 Command::handle 的"整行剩余"约定一致
Command::Result do_mcp(Agent&, const std::string& rest)
{
    mcp::McpRegistry& reg = mcp::McpRegistry::instance();

    if (rest.empty())
    {
        const auto infos = reg.list();
        if (infos.empty())
        {
            std::cout << "没有配置 MCP server(config.json 的 mcp.servers 为空或不存在)\n";
            return Command::Result::Handled;
        }

        for (const auto& i : infos)
        {
            std::cout << (i.enabled ? "[on]  " : "[off] ") << i.name << "  "
                      << mcp::to_string(i.state) << "  工具 " << i.tools << " 个";

            if (!i.error.empty())
                std::cout << "  " << i.error;
            std::cout << "\n";
        }
        return Command::Result::Handled;
    }

    if (rest == "tools")
    {
        const auto tools = reg.tool_entries();
        if (tools.empty())
        {
            std::cout << "当前没有可用的 MCP 工具(用 /mcp reload 加载)\n";
            return Command::Result::Handled;
        }
        for (const auto& t : tools)
            std::cout << t->name << "\n";
        return Command::Result::Handled;
    }

    std::string name;
    if (take_name(rest, "on ", name))
    {
        if (reg.enable(name))
            std::cout << "已启用 " << name << "(工具 " << pick(reg.list(), name).tools << " 个)\n";
        else
            std::cout << "没有这个 MCP server: " << name << "\n";
        return Command::Result::Handled;
    }
    if (take_name(rest, "off ", name))
    {
        if (reg.disable(name))
            std::cout << "已停用 " << name << "\n";
        else
            std::cout << "没有这个 MCP server: " << name << "\n";
        return Command::Result::Handled;
    }

    // 唯一会连网的入口。工具是 0 个或 Failed 时靠它重连
    if (rest == "reload")
    {
        for (const auto& i : reg.list())
            reg.reload(i.name);
        std::cout << "已重新加载全部 MCP server,用 /mcp 看结果\n";
        return Command::Result::Handled;
    }
    if (take_name(rest, "reload ", name))
    {
        if (reg.reload(name))
            std::cout << "已重新加载 " << name << "(工具 " << pick(reg.list(), name).tools
                      << " 个)\n";
        else
            std::cout << "重新加载 " << name << " 失败: " << pick(reg.list(), name).error << "\n";
        return Command::Result::Handled;
    }

    std::cout << "用法: /mcp [on <名字>|off <名字>|reload [名字]|tools]\n";
    return Command::Result::Handled;
}

// /tools 只管内置工具,MCP 的开关在 /mcp
Command::Result do_tools(Agent&, const std::string& rest)
{
    ToolRegistry& reg = ToolRegistry::instance();

    if (rest.empty())
    {
        const auto items = reg.list();
        if (items.empty())
        {
            std::cout << "没有内置工具\n";
            return Command::Result::Handled;
        }

        for (const auto& it : items)
            std::cout << (it.enabled ? "[on]  " : "[off] ") << it.name << "\n";
        return Command::Result::Handled;
    }

    std::string name;
    if (take_name(rest, "on ", name))
    {
        if (reg.enable(name))
            std::cout << "已启用 " << name << "\n";
        else
            std::cout << "没有这个内置工具: " << name << "\n";
        return Command::Result::Handled;
    }
    if (take_name(rest, "off ", name))
    {
        if (reg.disable(name))
            std::cout << "已停用 " << name << "\n";
        else
            std::cout << "没有这个内置工具: " << name << "\n";
        return Command::Result::Handled;
    }

    std::cout << "用法: /tools [on <名字>|off <名字>]\n";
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
        {"/?", do_help},
        {"/models", do_models},
        {"/model", do_model},
        {"/load", do_load},
        {"/save", do_save},
        {"/clear", do_clear},
        {"/mcp", do_mcp},
        {"/tools", do_tools},
        {"/exit", do_exit},
    };

    const auto it = table.find(name);
    if (it == table.end())
    {  // 以 '/' 开头但表里没有:当未知命令,别发给模型
        std::cout << "未知命令: " << name << ",输入 /? 查看可用命令\n";
        return Result::Handled;
    }

    return it->second(agent, rest);
}
