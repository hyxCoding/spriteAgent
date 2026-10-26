#include "tools/tools.hpp"
#include "tools/calculator.hpp"
#include "tools/image_tool.hpp"
#include "tools/io_tools.hpp"
#include "tools/shell_tool.hpp"
#include "agent.hpp"
#include "message/message.hpp"
#include <json.hpp>
#include <iostream>
#include <utility>
#include <vector>

using nlohmann::json;

namespace {

// shell 工具要跨调用保留状态(并发计数、策略),所以用函数内静态实例
ShellTool& shell_tool() {
    static ProcessRunner runner(/*max_concurrent=*/4, /*max_output=*/32 * 1024);
    static ShellPolicy   policy;
    static ShellTool     tool(runner, policy);
    return tool;
}

// 子代理:同步跑完一整轮 Agent::run,把最终回答当工具结果返回。
// 走的是 Agent(true),也就是 subagent 那套系统提示词 + 更小的轮数上限。
// 子代理拿不到主代理的对话历史,所以 task 必须自包含。
//
// 注意:"子代理不能再申请子代理"目前只靠 subagent 系统提示词约束,
// 代码层没有拦截。以后要硬约束,在 execute 里加一个深度判断即可。
std::string run_subagent(const std::string& argument,
                         const std::function<LLMClient()>& provider) {
    json j = json::parse(argument, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        return "错误:参数不是合法 JSON";
    }

    auto it = j.find("task");
    if (it == j.end() || !it->is_string()) {
        return "错误:缺少字符串字段 task";
    }

    std::string task = it->get<std::string>();
    if (task.empty()) {
        return "错误:task 不能为空";
    }

    if (!provider) {
        return "错误:子代理的客户端未配置";
    }

    Agent sub(/*is_subagent=*/true);
    sub.add_client(provider());

    std::string result = sub.run(task);   // 阻塞到子代理跑完
    if (result.empty()) {
        return "错误:子代理没有返回内容";
    }
    return result;
}

} // namespace

Tools::Tools()
    : m_tools()
{
    // 名字只能用字母/数字/下划线(OpenAI 的 function name 规则),所以不用 :: 分隔
    m_tools["calculator_add"] = Entry{
        "对两个整数求和,返回和的字符串形式",
        R"({"type":"object","properties":{"a":{"type":"integer","description":"第一个加数"},"b":{"type":"integer","description":"第二个加数"}},"required":["a","b"]})",
        Calculator::add
    };

    // 视觉模型由外部注入,和子代理共用 m_client_provider;捕获 this 的理由同 spawn_subagent
    m_tools["recognize_image"] = Entry{
        "读取本地图片并按要求调用视觉模型处理,返回图片识别结果",
        R"({"type":"object","properties":{"path":{"type":"string","description":"本地图片文件路径"},"requirement":{"type":"string","description":"图片处理要求,例如描述图片内容或识别其中的文字"}},"required":["path","requirement"]})",
        [this](const std::string& argument) { return ImageTool::recognize_image(argument, m_client_provider); }
    };

    m_tools["run_shell"] = Entry{
        "在本机执行一条命令,返回合并后的输出和退出码。Windows 走 cmd /c,Linux/macOS 走 /bin/sh -c",
        R"({"type":"object","properties":{"cmd":{"type":"string","description":"要执行的完整命令行"},"timeout_ms":{"type":"integer","description":"超时毫秒数,默认 30000,范围 1000-600000"}},"required":["cmd"]})",
        [](const std::string& argument) { return shell_tool().execute(argument); }
    };

    // 文件读写:优先于 run_shell,避免拼 echo / 重定向带来的转义问题
    m_tools["read_file"] = Entry{
        "读取本地文本文件,返回带行号的内容。每行开头的 \"行号| \" 和文件头部的元信息只是定位用,不属于文件内容。支持分段读:offset 指定起始行(从 1 开始),limit 指定最多读多少行。单次返回内容最多 32KB,超了会截断并提示用 offset 继续",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"offset":{"type":"integer","description":"起始行号,从 1 开始,默认 1"},"limit":{"type":"integer","description":"最多读多少行,默认 2000,上限 5000"}},"required":["path"]})",
        IO::tool_read_file
    };

    m_tools["write_file"] = Entry{
        "把文本写入本地文件,默认覆盖原内容;父目录不存在会自动创建。整文件重写用这个,局部改动请用 edit_file",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"content":{"type":"string","description":"要写入的完整内容"},"append":{"type":"boolean","description":"true 表示追加到文件末尾,默认 false表示覆盖"}},"required":["path","content"]})",
        IO::tool_write_file
    };

    m_tools["edit_file"] = Entry{
        "局部修改文件:把 old_text 原样替换成 new_text。old_text 必须与文件内容完全一致(含缩进和换行),默认要求唯一匹配",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"old_text":{"type":"string","description":"要被替换的原文片段,必须与文件内容完全一致"},"new_text":{"type":"string","description":"替换后的新内容,留空表示删除"},"replace_all":{"type":"boolean","description":"true 表示替换所有匹配处,默认 false表示 要求唯一匹配"}},"required":["path","old_text","new_text"]})",
        IO::tool_edit_file
    };

    // 捕获 this 是为了取 m_client_provider;Tools 是单例且禁了拷贝/移动,
    // 实例地址永远不变,不存在悬垂
    m_tools["spawn_subagent"] = Entry{
        "启动一个子代理独立完成一项子任务,阻塞等待它跑完后返回结果文本。"
        "子代理看不到当前对话,任务描述必须自包含(背景、要求、期望产出)",
        R"({"type":"object","properties":{"task":{"type":"string","description":"交给子代理的完整任务描述,需包含足够上下文和明确的期望产出"}},"required":["task"]})",
        [this](const std::string& argument) { return run_subagent(argument, m_client_provider); }
    };
}

void Tools::set_client_provider(std::function<LLMClient()> provider) {
    m_client_provider = std::move(provider);
}

std::string Tools::execute(const std::string& name,const std::string& argument) {
    auto it = m_tools.find(name);
    if(it != m_tools.end()) {
        return it->second.fn(argument);
    }
    return "错误:找不到工具 " + name;
}

json Tools::schema() const {
    json arr = json::array();
    for (const auto& kv : m_tools) {
        auto params = json::parse(kv.second.parameters, nullptr, false);
        if (params.is_discarded()) {   // 注册时 schema 写错了,跳过这个工具别把脏数据发出去
            std::cerr << "[工具schema非法] " << kv.first << "\n";
            continue;
        }
        arr.push_back({
            {"type", "function"},
            {"function", {
                {"name", kv.first},
                {"description", kv.second.description},
                {"parameters", std::move(params)}
            }}
        });
    }
    return arr;
}
