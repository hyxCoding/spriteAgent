#pragma once

#include <json_fwd.hpp>
#include <string>
#include <map>
#include <functional>

class Tools {
public:

    Tools(const Tools&) = delete;
    Tools(Tools&&) = delete;
    Tools& operator=(const Tools&) = delete;
    Tools& operator=(Tools&&) = delete;

    ~Tools() = default;

    static Tools& instance() {
        static Tools tools;
        return tools;
    }

    std::string execute(const std::string& name,const std::string& argument);

    // OpenAI 标准 tools 数组:
    //   [{"type":"function","function":{"name","description","parameters"}}]
    // parameters 是 JSON Schema,直接放进请求体
    nlohmann::json schema() const;

private:
    Tools();

    // 一个工具的注册信息:给模型看的说明 + 参数 JSON Schema 文本 + 真正的实现
    struct Entry {
        std::string description;
        std::string parameters;   // JSON Schema,注册时写死,取用时再解析
        std::function<std::string(const std::string&)> fn;
    };

    std::map<std::string, Entry> m_tools;
};
