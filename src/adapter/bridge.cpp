#include "adapter/bridge.hpp"
#include <json.hpp>

#include <utility>

namespace adapter
{

std::vector<ToolSpec> tools_from_schema(const nlohmann::json& schema)
{
    std::vector<ToolSpec> out;
    if (!schema.is_array())
        return out;

    out.reserve(schema.size());
    for (const auto& item : schema)
    {
        if (!item.is_object())
            continue;

        // 标准写法把 name / description / parameters 包在 function 里；
        // 也兼容直接摊平在顶层
        const nlohmann::json* fn = &item;
        auto nested = item.find("function");
        if (nested != item.end() && nested->is_object())
            fn = &(*nested);

        ToolSpec spec;

        auto name = fn->find("name");
        if (name == fn->end() || !name->is_string())
            continue;
        spec.name = name->get<std::string>();
        if (spec.name.empty())
            continue;

        auto desc = fn->find("description");
        if (desc != fn->end() && desc->is_string())
            spec.description = desc->get<std::string>();

        auto params = fn->find("parameters");
        if (params != fn->end() && !params->is_null())
            spec.parameters = params->dump();  // ToolSpec 存的是 JSON Schema 原文

        out.push_back(std::move(spec));
    }
    return out;
}

}  // namespace adapter
