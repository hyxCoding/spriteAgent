#pragma once

#include <climits>
#include <cmath>
#include <cstddef>
#include <json.hpp>
#include <string>

// 工具参数与协议响应的 JSON 取值统一入口。
// 约定:一律不抛。形状可能不对,所以只返回 bool,由调用方决定报错还是跳过。
namespace json_util
{

// 把 arguments 文本解析成 JSON 对象;半截 JSON、不是对象都算失败
inline bool as_object(const std::string& text, nlohmann::json& out)
{
    out = nlohmann::json::parse(text, nullptr, false);
    return !out.is_discarded() && out.is_object();
}

// 必填字符串。缺字段、null、类型不对都返回 false
inline bool get_str(const nlohmann::json& j, const char* key, std::string& out)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_string())
        return false;
    out = it->get<std::string>();
    return true;
}

// 可选字符串。缺字段 / null 返回 true 且不动 out;存在但不是字符串返回 false
inline bool get_str_opt(const nlohmann::json& j, const char* key, std::string& out)
{
    const auto it = j.find(key);
    if (it == j.end() || it->is_null())
        return true;
    if (!it->is_string())
        return false;
    out = it->get<std::string>();
    return true;
}

// 必填整数。容忍 64.0,拒绝 64.7 / 字符串 / 越界,免得静默截断
inline bool get_int(const nlohmann::json& j, const char* key, int& out)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number())
        return false;

    const double v = it->get<double>();
    if (!std::isfinite(v) || v != std::floor(v))
        return false;
    if (v < static_cast<double>(INT_MIN) || v > static_cast<double>(INT_MAX))
        return false;

    out = static_cast<int>(v);
    return true;
}

// 可选整数。缺字段 / null 返回 true 且不动 out;存在但不是整数返回 false
inline bool get_int_opt(const nlohmann::json& j, const char* key, int& out)
{
    const auto it = j.find(key);
    if (it == j.end() || it->is_null())
        return true;
    return get_int(j, key, out);
}

// 必填浮点。NaN / Inf 直接拒绝,进了图像计算会一路传成脏数据
inline bool get_num(const nlohmann::json& j, const char* key, double& out)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number())
        return false;

    const double v = it->get<double>();
    if (!std::isfinite(v))
        return false;

    out = v;
    return true;
}

// 可选非负整数。缺字段 / null 用 def;给了但不是非负整数返回 false
inline bool
get_size_opt(const nlohmann::json& j, const char* key, std::size_t def, std::size_t& out)
{
    const auto it = j.find(key);
    if (it == j.end() || it->is_null())
    {
        out = def;
        return true;
    }
    if (it->is_number_unsigned())
    {
        out = static_cast<std::size_t>(it->get<unsigned long long>());
        return true;
    }
    if (it->is_number_integer())
    {
        const long long v = it->get<long long>();
        if (v < 0)
            return false;
        out = static_cast<std::size_t>(v);
        return true;
    }
    return false;
}

// 可选布尔。缺字段 / null 用 def
inline bool get_bool_opt(const nlohmann::json& j, const char* key, bool def, bool& out)
{
    const auto it = j.find(key);
    if (it == j.end() || it->is_null())
    {
        out = def;
        return true;
    }
    if (!it->is_boolean())
        return false;
    out = it->get<bool>();
    return true;
}

// 不抛的 dump:非法 UTF-8 换成 U+FFFD。
// 请求体、工具结果、错误体都可能带脏字节,任何一处都不该让 dump 抛出去
inline std::string dump_safe(const nlohmann::json& j, int indent = -1)
{
    return j.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace);
}

}  // namespace json_util
