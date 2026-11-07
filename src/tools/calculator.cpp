#include "tools/calculator.hpp"

#include <climits>
#include <cmath>
#include <json.hpp>

using json = nlohmann::json;

namespace
{

// 不抛的整数读取:允许 64 / 64.0,拒绝 64.7、字符串和越界值。
// 参数是模型给的,什么形状都可能出现,不能靠 get<int>() 抛异常来兜
bool read_int(const json& j, const char* key, int& out)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number())
        return false;

    const double v = it->get<double>();  // 整数/浮点都取得到,不会抛
    if (!std::isfinite(v) || v != std::floor(v))
        return false;
    if (v < static_cast<double>(INT_MIN) || v > static_cast<double>(INT_MAX))
        return false;

    out = static_cast<int>(v);
    return true;
}

}  // namespace

std::string Calculator::add(const std::string& argument)
{
    // allow_exceptions=false:半截 JSON 不该让整轮对话中断
    const json j = json::parse(argument, nullptr, false);
    if (j.is_discarded() || !j.is_object())
        return "错误:参数不是合法的 JSON 对象";

    int a = 0;
    int b = 0;
    if (!read_int(j, "a", a))
        return "错误:缺少整数参数 a";
    if (!read_int(j, "b", b))
        return "错误:缺少整数参数 b";

    return std::to_string(a + b);
}
