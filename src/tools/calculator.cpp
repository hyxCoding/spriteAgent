#include "tools/calculator.hpp"

#include <json.hpp>

using json = nlohmann::json;

std::string Calculator::add(const std::string& argument)
{
    auto j = json::parse(argument);

    int a, b;

    if (j.contains("a") && !j["a"].is_null())
    {
        a = j["a"].get<int>();
    }
    else
    {
        return "缺少参数a";
    }

    if (j.contains("b") && !j["b"].is_null())
    {
        b = j["b"].get<int>();
    }
    else
    {
        return "缺少参数b";
    }

    return std::to_string(a + b);
}