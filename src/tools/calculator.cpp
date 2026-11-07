#include "tools/calculator.hpp"

#include <json.hpp>

#include "json_util.hpp"

using json = nlohmann::json;

std::string Calculator::add(const std::string& argument)
{
    json j;
    if (!json_util::as_object(argument, j))
        return "错误:参数不是合法的 JSON 对象";

    int a = 0;
    int b = 0;
    if (!json_util::get_int(j, "a", a))
        return "错误:缺少整数参数 a";
    if (!json_util::get_int(j, "b", b))
        return "错误:缺少整数参数 b";

    return std::to_string(a + b);
}
