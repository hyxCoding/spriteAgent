#include "tools/tools.hpp"
#include "tools/calculator.hpp"
#include "tools/image_tool.hpp"
#include "tools/shell_tool.hpp"
#include <json.hpp>
#include <iostream>
#include <utility>

using nlohmann::json;

namespace {

// shell 工具要跨调用保留状态(并发计数、策略),所以用函数内静态实例
ShellTool& shell_tool() {
    static ProcessRunner runner(/*max_concurrent=*/4, /*max_output=*/32 * 1024);
    static ShellPolicy   policy;
    static ShellTool     tool(runner, policy);
    return tool;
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

    m_tools["recognize_image"] = Entry{
        "读取本地图片并按要求调用视觉模型处理,返回图片识别结果",
        R"({"type":"object","properties":{"path":{"type":"string","description":"本地图片文件路径"},"requirement":{"type":"string","description":"图片处理要求,例如描述图片内容或识别其中的文字"}},"required":["path","requirement"]})",
        ImageTool::recognize_image
    };

    m_tools["run_shell"] = Entry{
        "在本机执行一条命令,返回合并后的输出和退出码。Windows 走 cmd /c,Linux/macOS 走 /bin/sh -c",
        R"({"type":"object","properties":{"cmd":{"type":"string","description":"要执行的完整命令行"},"timeout_ms":{"type":"integer","description":"超时毫秒数,默认 30000,范围 1000-600000"}},"required":["cmd"]})",
        [](const std::string& argument) { return shell_tool().execute(argument); }
    };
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
