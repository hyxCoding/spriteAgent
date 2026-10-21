#include "tools/tools.hpp"
#include "tools/calculator.hpp"
#include "tools/image_tool.hpp"
#include <json.hpp>
#include <iostream>
#include <utility>

using nlohmann::json;

Tools::Tools()
    : m_tools()
{
    // 名字只能用字母/数字/下划线(OpenAI 的 function name 规则),所以不用 :: 分隔
    m_tools["calculator_add"] = Entry{
        "对两个整数求和,返回和的字符串形式",
        R"({"type":"object","properties":{"a":{"type":"integer","description":"第一个加数"},"b":{"type":"integer","description":"第二个加数"}},"required":["a","b"]})",
        Calculator::add
    };

    m_tools["read_image_base64"] = Entry{
        "读取本地图片文件,返回 data URL(data:image/xxx;base64,...),可直接作为图片输入",
        R"({"type":"object","properties":{"path":{"type":"string","description":"图片文件路径"}},"required":["path"]})",
        ImageTool::read_image_data_url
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
