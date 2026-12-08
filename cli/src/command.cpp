#include "command.hpp"

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "agent.hpp"
#include "common/encoding.hpp"
#include "common/str_util.hpp"
#include "db/history_db.hpp"
#include "mcp/mcp_registry.hpp"
#include "tools/tool_registry.hpp"

namespace
{

namespace fs = std::filesystem;

// rest 是命令名之后的整行剩余内容(已去掉首尾空白),路径类命令直接拿它当地址
using Handler = std::function<Command::Result(Command::Env&, const std::string& rest)>;

// 纯数字转 int64,非法(空串/含非数字/超过 18 位)返回 false。
// 会话 id 是 SQLite 的 rowid,别用 int 收
bool parse_id(const std::string& s, std::int64_t& out)
{
    if (s.empty() || s.size() > 18)
        return false;

    std::int64_t v = 0;
    for (const char c : s)
    {
        if (c < '0' || c > '9')
            return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    return true;
}

// 距今多久。列表按 updated_at 倒序,看的是"最近",相对时间比绝对时间好认,
// 也省掉 localtime 那套平台差异
std::string ago(std::int64_t ts)
{
    const std::int64_t d = static_cast<std::int64_t>(std::time(nullptr)) - ts;
    if (d < 60)
        return "刚刚";
    if (d < 3600)
        return std::to_string(d / 60) + " 分钟前";
    if (d < 86400)
        return std::to_string(d / 3600) + " 小时前";
    return std::to_string(d / 86400) + " 天前";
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

Command::Result do_help(Command::Env&, const std::string&)
{
    std::cout << "可用命令:\n"
                 "  /?                 显示这份帮助\n"
                 "  /models            列出全部模型及序号\n"
                 "  /model <序号>      切换模型\n"
                 "  /cd <目录>         切换工作目录,图片工具的根\n"
                 "  /pwd               显示当前工作目录\n"
                 "  /mcp               查看 MCP server 状态和工具数\n"
                 "  /mcp on|off <名>   启用 / 停用某个 server(不重连)\n"
                 "  /mcp reload [名]   重连并重拉工具列表,不写名字就是全部\n"
                 "  /mcp tools         列出已注入的 MCP 工具名\n"
                 "  /tools             列出内置工具及开关\n"
                 "  /tools on|off <名> 启用 / 停用某个内置工具\n"
                 "  /sessions          列出历史会话\n"
                 "  /resume <id>       切到某个会话,打印历史、恢复上下文和工作目录\n"
                 "  /new               开新会话,清空当前上下文\n"
                 "  /delete <id>       删除某个会话(不可恢复)\n"
                 "  /exit              退出\n";
    return Command::Result::Handled;
}

Command::Result do_models(Command::Env& c, const std::string&)
{
    const auto names = c.agent.client_names();
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        std::cout << i + 1 << ". " << names[i] << "\n";
    }
    return Command::Result::Handled;
}

Command::Result do_model(Command::Env& c, const std::string& rest)
{
    Agent& agent = c.agent;

    if (rest.empty())
    {  // 没给序号:只列清单,不切换
        std::cout << "用法: /model <序号>\n";
        return do_models(c, rest);
    }

    std::int64_t id = 0;
    if (!parse_id(rest, id) || id < 1 || id > agent.client_count())
    {
        std::cout << "序号无效,可选范围 1-" << agent.client_count() << "\n";
        return Command::Result::Handled;
    }

    agent.switch_client(static_cast<int>(id - 1));
    // 模型名只留最后一段,去掉 deepseek-ai/ 这类厂商前缀
    std::cout << "模型已经切换为 " << str::after_last_slash(agent.current_client().config.model)
              << "\n";
    return Command::Result::Handled;
}

// /cd 换工作目录。图片工具只认这个目录下的索引,换掉就等于换了个世界
Command::Result do_cd(Command::Env& c, const std::string& rest)
{
    if (rest.empty())
    {
        std::cout << "用法: /cd <目录>\n";
        return Command::Result::Handled;
    }

    // 相对路径按当前工作目录算;还没设过就按进程目录算
    fs::path p = encoding::to_path(rest);
    if (p.empty())
    {
        std::cout << "路径无效: " << rest << "\n";
        return Command::Result::Handled;
    }

    if (p.is_relative())
    {
        const std::string& base = c.agent.workspace();
        if (base.empty())
        {
            std::error_code ec;
            p = fs::absolute(p, ec);
        }
        else
        {
            p = encoding::to_path(base) / p;
        }
    }

    auto r = c.agent.set_workspace(encoding::path_to_utf8(p));
    if (!r)
    {
        std::cout << "切换失败: " << r.detail << "\n";
        return Command::Result::Handled;
    }

    std::cout << "工作目录: " << c.agent.workspace() << "\n";
    return Command::Result::Handled;
}

Command::Result do_pwd(Command::Env& c, const std::string&)
{
    const std::string& dir = c.agent.workspace();
    if (dir.empty())
        std::cout << "未设置工作目录(用 /cd 设置,否则图片工具不可用)\n";
    else
        std::cout << dir << "\n";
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
Command::Result do_mcp(Command::Env&, const std::string& rest)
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
Command::Result do_tools(Command::Env&, const std::string& rest)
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

Command::Result do_exit(Command::Env&, const std::string&)
{
    return Command::Result::Exit;
}

// /sessions 只列,不切。* 标出当前会话
Command::Result do_sessions(Command::Env& c, const std::string&)
{
    if (!c.db.is_open())
    {
        std::cout << "会话库未打开,本次运行不落库\n";
        return Command::Result::Handled;
    }

    auto r = c.db.list_sessions();
    if (!r)
    {
        std::cout << "读取会话列表失败: " << r.detail << "\n";
        return Command::Result::Handled;
    }
    if (r.value.empty())
    {
        std::cout << "还没有会话\n";
        return Command::Result::Handled;
    }

    for (const auto& s : r.value)
    {
        std::cout << (s.id == c.current ? "* " : "  ") << s.id << "  "
                  << (s.title.empty() ? "(未命名)" : s.title) << "  " << ago(s.updated_at) << "\n";
    }
    return Command::Result::Handled;
}

// /resume 先打印历史 QA,再把上下文整份换掉,最后恢复会话记的工作目录。
// 上下文读不出来就不切 —— 半截上下文继续跑会把库写坏
Command::Result do_resume(Command::Env& c, const std::string& rest)
{
    if (!c.db.is_open())
    {
        std::cout << "会话库未打开,无法恢复\n";
        return Command::Result::Handled;
    }

    std::int64_t id = 0;
    if (!parse_id(rest, id))
    {
        std::cout << "用法: /resume <会话 id>,用 /sessions 查看\n";
        return Command::Result::Handled;
    }

    auto turns = c.db.load_turns(id);
    if (!turns)
    {
        std::cout << "读取会话 " << id << " 失败: " << turns.detail << "\n";
        return Command::Result::Handled;
    }

    auto ctx = c.db.load_context(id);
    if (!ctx)
    {
        std::cout << "会话 " << id << " 的上下文无法恢复: " << ctx.detail << "\n";
        return Command::Result::Handled;
    }

    // 会话行只在 commit_turn 里建,所以"QA 和上下文都空"就等于没有这个会话
    if (turns.value.empty() && ctx.value.messages.empty())
    {
        std::cout << "没有 id 为 " << id << " 的会话\n";
        return Command::Result::Handled;
    }

    // usage 和 workspace 先取出来,messages 紧接着被 move
    const int usage = ctx.value.usage;
    const std::string workspace = ctx.value.workspace;

    c.agent.set_context(std::move(ctx.value.messages));
    c.agent.set_usage(usage);
    c.current = id;

    std::cout << "已切到会话 " << id << ",历史 " << turns.value.size() << " 轮\n";

    // 工作目录跟着会话走。目录可能已经被删掉或挪走,打不开只警告,不挡恢复
    if (!workspace.empty())
    {
        if (auto r = c.agent.set_workspace(workspace); !r)
        {
            std::cout << "工作目录 " << workspace << " 打不开: " << r.detail << "\n";
            if (!c.agent.workspace().empty())
                std::cout << "仍使用: " << c.agent.workspace() << "(可用 /cd 重设)\n";
        }
        else
        {
            std::cout << "工作目录: " << c.agent.workspace() << "\n";
        }
    }
    for (const auto& t : turns.value)
    {
        std::cout << "你: " << t.question << "\n";
        std::cout << "模型: " << t.answer << "\n";
    }
    return Command::Result::Handled;
}

// 只清内存,不删库:旧会话原样留着,/resume 还能回去
Command::Result do_new(Command::Env& c, const std::string&)
{
    c.agent.set_context(std::vector<msg::Message>{});
    c.agent.set_usage(0);  // 新会话的用量从零开始,别拿上个会话的额度去判压缩
    c.agent.reset_workspace();
    c.current = 0;
    std::cout << "已开始新会话,上下文已清空\n";
    return Command::Result::Handled;
}

// /delete 真的删库。删掉的是当前会话就顺手清空上下文 ——
// 会话都没了,留着上下文只会让下一轮以"无会话"状态接着旧话题跑
Command::Result do_delete(Command::Env& c, const std::string& rest)
{
    if (!c.db.is_open())
    {
        std::cout << "会话库未打开,无法删除\n";
        return Command::Result::Handled;
    }

    std::int64_t id = 0;
    if (!parse_id(rest, id))
    {
        std::cout << "用法: /delete <会话 id>,用 /sessions 查看\n";
        return Command::Result::Handled;
    }

    auto r = c.db.remove_session(id);
    if (!r)
    {
        std::cout << "删除会话 " << id << " 失败: " << r.detail << "\n";
        return Command::Result::Handled;
    }
    if (!r.value)
    {
        std::cout << "没有 id 为 " << id << " 的会话\n";
        return Command::Result::Handled;
    }

    if (c.current == id)
    {
        c.agent.set_context(std::vector<msg::Message>{});
        c.agent.set_usage(0);
        c.current = 0;
        std::cout << "已删除当前会话 " << id << ",上下文已清空\n";
        return Command::Result::Handled;
    }

    std::cout << "已删除会话 " << id << "\n";
    return Command::Result::Handled;
}

}  // namespace

Command::Result Command::handle(const std::string& input, Env env)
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
        {"/cd", do_cd},
        {"/pwd", do_pwd},
        {"/mcp", do_mcp},
        {"/tools", do_tools},
        {"/sessions", do_sessions},
        {"/resume", do_resume},
        {"/new", do_new},
        {"/delete", do_delete},
        {"/exit", do_exit},
    };

    const auto it = table.find(name);
    if (it == table.end())
    {  // 以 '/' 开头但表里没有:当未知命令,别发给模型
        std::cout << "未知命令: " << name << ",输入 /? 查看可用命令\n";
        return Result::Handled;
    }

    return it->second(env, rest);
}
