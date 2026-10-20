#pragma once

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

private:
    Tools();
    std::map<std::string, std::function<std::string(const std::string&)>> m_tools;
};