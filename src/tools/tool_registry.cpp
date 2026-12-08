#include "tools/tool_registry.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tools/calculator.hpp"
#include "tools/image_tool.hpp"
#include "tools/index_tool.hpp"
#include "tools/interaction_tool.hpp"

namespace
{

// 不关心调用环境的工具包一层,把第二个参数丢掉
template <typename F>
ToolFn plain(F f)
{
    return [f](const std::string& argument, ToolContext&) { return f(argument); };
}

// 造一个模板项。构造完就只读,各 Tools 实例共享同一个 shared_ptr
std::shared_ptr<const ToolEntry>
make_entry(const char* name, std::string description, const char* schema, ToolFn fn)
{
    auto e = std::make_shared<ToolEntry>();
    e->name = name;
    e->description = std::move(description);
    e->parameters = make_schema(schema);
    e->fn = std::move(fn);
    return e;
}

// 全部内置工具。新增一个工具只改这个函数:一行 push_back,声明和实现都在
// 同一个 ToolEntry 里,不用再去别处同步第二份声明表,也不用动系统提示词
std::vector<std::shared_ptr<const ToolEntry>> make_builtin_entries()
{
    std::vector<std::shared_ptr<const ToolEntry>> out;

    out.push_back(make_entry(
        "calculator_add",
        "对两个整数求和,返回和的字符串形式",
        R"({"type":"object","properties":{"a":{"type":"integer","description":"第一个加数"},"b":{"type":"integer","description":"第二个加数"}},"required":["a","b"]})",
        plain(Calculator::add)));

    // 这三个要走外部注入的视觉 / 生图模型,所以直接吃 ctx
    out.push_back(make_entry(
        "recognize_image",
        "让视觉模型看一张已索引的 png 并按要求处理,返回识别结果。只接受索引 id,不接受路径",
        R"({"type":"object","properties":{"id":{"type":"string","description":"图片索引 ID"},"requirement":{"type":"string","description":"图片处理要求,例如描述图片内容或识别其中的文字"}},"required":["id","requirement"]})",
        ImageTool::recognize_image));

    // 生图和识图都是单轮多模态、用完即弃:结果直接落盘,上下文里只留新 id。
    // 用不用它由任务复杂度决定 —— 元素多、要具体构图时才用
    out.push_back(make_entry(
        "generate_image",
        "生成图片并保存到工作目录。给了 image_ids 就是图生图(按这些图改或参考),"
        "不给就是纯文生图。",
        R"({"type":"object","properties":{"prompt":{"type":"string","description":"图片描述,越具体越好"},"image_ids":{"type":"array","items":{"type":"string"},"description":"输入图的索引 ID,最多 3 个。"},"name":{"type":"string","description":"输出文件名,不带 .png,例如 hero。"},"size":{"type":"string","description":"尺寸,形如 1024x1024。省略则用服务端默认"},"background":{"type":"string","description":"背景,transparent 或 opaque。省略则用服务端默认"}},"required":["prompt","name"]})",
        ImageTool::generate_image));

    // ---------- 图像编辑 ----------
    // 编辑类工具就地改写 id 指向的图,没有输出参数
    out.push_back(make_entry(
        "image_resize",
        "缩放图片。w / h / scale 三个都必填,scale 决定怎么解释 w 和 h:"
        "scale=true 时 w/h 是百分比(200 表示放大到 200%),scale=false 时是目标像素尺寸。"
        "用最近邻插值,适合像素风;放大普通图片会有锯齿。直接改写原图",
        R"({"type":"object","properties":{"id":{"type":"string","description":"图片索引 ID"},"w":{"type":"integer","description":"宽度"},"h":{"type":"integer","description":"高度"},"scale":{"type":"boolean","description":"true: w/h 按百分比缩放;false: w/h 是目标像素尺寸"}},"required":["id","w","h","scale"]})",
        ImageTool::image_resize));

    out.push_back(make_entry(
        "image_trim",
        "按 alpha 裁掉四周的透明空白,只保留实际内容的外接矩形，直接改写原图。",
        R"({"type":"object","properties":{"id":{"type":"string","description":"图片索引 ID,原地修改"}},"required":["id"]})",
        ImageTool::image_trim));

    out.push_back(make_entry(
        "image_stitch",
        "把多张图片按网格拼成一张图集。"
        "格子尺寸取所有帧里最大的那个,每帧保持原尺寸居中摆放,"
        "name 必填。",
        R"({"type":"object","properties":{"frame_ids":{"type":"array","description":"帧的索引 ID 列表,按从左到右、从上到下依次摆放","items":{"type":"string"}},"name":{"type":"string","description":"输出文件名,不带 .png,例如 hero"},"rows":{"type":"integer","description":"行数。省略则按帧数自动计算"},"cols":{"type":"integer","description":"列数。省略则按帧数自动计算"},"auto_trim":{"type":"boolean","description":"拼接前是否自动裁掉每帧四周空白,默认 true"}},"required":["frame_ids","name"]})",
        ImageTool::image_stitch));

    out.push_back(make_entry(
        "image_split_frames",
        "把一张已经排成网格的精灵图拆成单帧文件。先按 alpha 把每帧的连通区域"
        "分割出来取包围盒,再用视觉模型把属于同一帧的碎块合并,按包围盒裁掉多余空白后逐帧存成"
        "<原图名>_01.png … _99.png。原图不动。",
        R"({"type":"object","properties":{"id":{"type":"string","description":"输入图集的索引 ID"}},"required":["id"]})",
        ImageTool::image_split_frames));

    // ---------- 文件索引 ----------
    // 模型看不到文件系统:工作目录里有哪些图、每张是干什么的,全靠这三个工具
    out.push_back(make_entry(
        "index_list",
        "列出工作目录里所有已索引的 png,按相对路径升序,每行: id | 相对路径 | 宽x高 | 描述。"
        "看不到文件系统,要知道有哪些图只能靠它",
        R"({"type":"object","properties":{"missing_only":{"type":"boolean","description":"true 只列还没有描述的,用来批量补描述"},"limit":{"type":"integer","description":"最多返回多少条,默认 200,上限 500"}}})",
        IndexTool::list));

    out.push_back(make_entry(
        "index_get",
        "按 id 查完整描述和尺寸,一次可以查多个。描述为空说明还没问过用户",
        R"({"type":"object","properties":{"ids":{"type":"array","items":{"type":"string"},"description":"索引 ID,最多 50 个"}},"required":["ids"]})",
        IndexTool::get));

    out.push_back(make_entry(
        "index_set_description",
        "写入一张或多张图的描述。描述来自用户,不要自己编",
        R"({"type":"object","properties":{"items":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string","description":"索引 ID"},"description":{"type":"string","description":"这张图是什么、干什么用的,一两句话"}},"required":["id","description"]},"description":"最多 50 条"}},"required":["items"]})",
        IndexTool::set_description));

    // ---------- 交互 ----------
    // 一个阻塞等用户输入,一个只做显示;回调由上层注入,没装就返回失败
    out.push_back(make_entry(
        "ask_user",
        "向用户提问并等他的回答,"
        "答案会作为工具结果返回。缺关键信息、或要在几种方案里选一个的时候用它;"
        "能从上下文推断的不要问。"
        "提供的options要能引导用户,用户的回答可以是自定义的,不一定基于所提供options",
        R"({"type":"object","properties":{"question":{"type":"string","description":"要用户决定什么,一句话说清"},"options":{"type":"array","items":{"type":"string"},"maxItems":4,"description":"候选答案,最多 4 个"},"multiple":{"type":"boolean","description":"true 表示允许多选,默认 false"}},"required":["question"]})",
        InteractionTool::ask_user));

    out.push_back(make_entry(
        "report_summary",
        "把一个阶段的结论展示给用户,让长任务中间有可读的节点;"
        "每个关键阶段结束后用一次,不要拿它代替最终回答",
        R"({"type":"object","properties":{"body":{"type":"string","description":"用一句话总结当前进度,20至40字左右"}},"required":["body"]})",
        InteractionTool::report_summary));

    return out;
}

bool exists_in(const std::vector<std::shared_ptr<const ToolEntry>>& entries,
               const std::string& name)
{
    for (const auto& e : entries)
    {
        if (e->name == name)
            return true;
    }
    return false;
}

}  // namespace

ToolRegistry& ToolRegistry::instance()
{
    static ToolRegistry registry;
    return registry;
}

ToolRegistry::ToolRegistry() : m_entries(make_builtin_entries())
{
}

std::vector<std::shared_ptr<const ToolEntry>> ToolRegistry::available() const
{
    std::vector<std::shared_ptr<const ToolEntry>> out;
    out.reserve(m_entries.size());

    for (const auto& e : m_entries)
    {
        if (m_disabled.count(e->name) == 0)
            out.push_back(e);
    }
    return out;
}

bool ToolRegistry::enable(const std::string& name)
{
    if (!exists_in(m_entries, name))
        return false;

    m_disabled.erase(name);
    return true;
}

bool ToolRegistry::disable(const std::string& name)
{
    // 名字拼错就别记了,否则会留下一条永远不生效的禁用
    if (!exists_in(m_entries, name))
        return false;

    m_disabled.insert(name);
    return true;
}

std::vector<ToolRegistry::Info> ToolRegistry::list() const
{
    std::vector<Info> out;
    out.reserve(m_entries.size());

    for (const auto& e : m_entries)
        out.push_back(Info{e->name, m_disabled.count(e->name) == 0});
    return out;
}
