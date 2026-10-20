#include "tools/tools.hpp"
#include "tools/calculator.hpp"

Tools::Tools()
    : m_tools()
{
    m_tools["calculator::add"] = Calculator::add;
}

std::string Tools::execute(const std::string& name,const std::string& argument) {
    auto it = m_tools.find(name);
    if(it != m_tools.end()) {
        return it->second(argument);
    }
    return "找不到工具";
}