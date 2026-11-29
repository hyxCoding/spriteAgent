#include "tools/tool_registry.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tools/calculator.hpp"
#include "tools/image_tool.hpp"
#include "tools/interaction_tool.hpp"
#include "tools/io_tools.hpp"
#include "tools/shell_tool.hpp"

namespace
{

// shell 工具要跨调用保留状态(并发计数、策略),所以用函数内静态实例
ShellTool& shell_tool()
{
    static ProcessRunner runner(/*max_concurrent=*/4, /*max_output=*/32 * 1024);
    static ShellPolicy policy;
    static ShellTool tool(runner, policy);
    return tool;
}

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

    // 名字只能用字母/数字/下划线(OpenAI 的 function name 规则),所以不用 :: 分隔
    out.push_back(make_entry(
        "calculator_add",
        "对两个整数求和,返回和的字符串形式",
        R"({"type":"object","properties":{"a":{"type":"integer","description":"第一个加数"},"b":{"type":"integer","description":"第二个加数"}},"required":["a","b"]})",
        plain(Calculator::add)));

    // 这两个要走外部注入的视觉 / 生图模型,所以直接吃 ctx
    out.push_back(make_entry(
        "recognize_image",
        "读取本地图片并按要求调用视觉模型处理,返回图片识别结果",
        R"({"type":"object","properties":{"path":{"type":"string","description":"本地图片文件路径"},"requirement":{"type":"string","description":"图片处理要求,例如描述图片内容或识别其中的文字"}},"required":["path","requirement"]})",
        ImageTool::recognize_image));

    // 生图和识图都是单轮多模态、用完即弃:结果直接落盘,上下文里只留 out_path。
    // 用不用它由任务复杂度决定 —— 元素多、要具体构图时才用
    out.push_back(make_entry(
        "generate_image",
        "生成或修改图片并保存到本地。给了 image_paths 就是图生图(按这些图改或参考),"
        "不给就是纯文生图。元素多、需要具体构图或画风时才用它;简单图形、纯色块、"
        "规则图案用代码画更可控。输出统一为 png,"
        "out_path 必须以 .png 结尾",
        R"({"type":"object","properties":{"prompt":{"type":"string","description":"图片描述,越具体越好:主体、动作、视角、风格、配色、构图"},"image_paths":{"type":"array","items":{"type":"string"},"description":"输入图路径,最多 3 张,只能是 png/jpg/jpeg/webp。给了就是图生图:在这些图的基础上改,或参考它们的风格与构图;不给就是纯文生图"},"out_path":{"type":"string","description":"保存路径,必须以 .png 结尾"},"size":{"type":"string","description":"尺寸,形如 1024x1024 或 1536x1024。省略则用服务端默认"},"background":{"type":"string","description":"背景,transparent 或 opaque。省略则用服务端默认"}},"required":["prompt","out_path"]})",
        ImageTool::generate_image));

    // ---------- 图像编辑 ----------
    // 省略 out_path 就覆盖 path;这些工具只做"调 Image 方法 + 写盘",不做算法
    out.push_back(make_entry(
        "image_info",
        "读取图片的尺寸、通道数、格式和文件大小,不修改文件。裁剪/"
        "缩放之前先用它确认尺寸,否则坐标只能靠猜",
        R"({"type":"object","properties":{"path":{"type":"string","description":"图片文件路径"}},"required":["path"]})",
        plain(ImageTool::image_info)));

    out.push_back(make_entry(
        "image_crop",
        "按像素矩形裁剪图片。坐标原点在左上角,x/y 是矩形左上角,w/h "
        "是宽高,都必须落在图片范围内。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"x":{"type":"integer","description":"裁剪区域左上角横坐标,从 0 开始"},"y":{"type":"integer","description":"裁剪区域左上角纵坐标,从 0 开始"},"w":{"type":"integer","description":"裁剪宽度,单位像素"},"h":{"type":"integer","description":"裁剪高度,单位像素"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path","x","y","w","h"]})",
        plain(ImageTool::image_crop)));

    out.push_back(make_entry(
        "image_resize",
        "缩放图片,二选一:给 w + h 缩到指定像素尺寸,或给 scale_x + scale_y "
        "按比例缩放。用最近邻插值,适合像素风;放大普通图片会有锯齿。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"w":{"type":"integer","description":"目标宽度,单位像素,需与 h 同时给出"},"h":{"type":"integer","description":"目标高度,单位像素,需与 w 同时给出"},"scale_x":{"type":"number","description":"横向缩放比例,例如 0.5 表示缩小一半,需与 scale_y 同时给出"},"scale_y":{"type":"number","description":"纵向缩放比例,需与 scale_x 同时给出"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
        plain(ImageTool::image_resize)));

    out.push_back(make_entry(
        "image_trim",
        "按 alpha "
        "裁掉四周的透明空白,"
        "只保留实际内容的外接矩形。这是拼接图集、帧对齐之前的标准步骤。图片必须是 4 "
        "通道(带 alpha)。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
        plain(ImageTool::image_trim)));

    out.push_back(make_entry(
        "image_stitch",
        "把多张图片按网格拼成一张图集。格子尺寸取所有帧里最大的那个,每帧保持原尺寸居中摆放,"
        "不缩放。所有帧都必须是 4 通道(带 alpha)。out_path 必填",
        R"({"type":"object","properties":{"frames":{"type":"array","description":"帧列表,按从左到右、从上到下依次摆放。每项是一个图片路径字符串","items":{"type":"string"}},"out_path":{"type":"string","description":"输出图集路径,必填"},"rows":{"type":"integer","description":"行数。省略则按帧数自动计算"},"cols":{"type":"integer","description":"列数。省略则按帧数自动计算"},"auto_trim":{"type":"boolean","description":"拼接前是否自动裁掉每帧四周空白,默认 true"}},"required":["frames","out_path"]})",
        plain(ImageTool::image_stitch)));

    out.push_back(make_entry(
        "image_register_bounds",
        "帧对齐:修一张已经排成网格的精灵图。先按 alpha 把每帧的连通区域分割出来取包围盒,"
        "再用视觉模型把属于同一帧的碎块合并,按包围盒裁掉多余空白,最后按最大帧尺寸居中重拼,"
        "结果写回原图。"
        "适合手绘或生图出来的图集里各帧大小不一、位置对不齐的情况。要求 4 通道(带 alpha)",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图集路径"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
        ImageTool::image_register_bounds));

    // shell_tool() 是函数内静态实例,得现取,不能直接取成员函数指针
    out.push_back(make_entry(
        "run_shell",
        "在本机执行一条命令,返回合并后的输出和退出码。Windows 走 cmd /c,Linux/macOS 走 /bin/sh "
        "-c",
        R"({"type":"object","properties":{"cmd":{"type":"string","description":"要执行的完整命令行"},"timeout_ms":{"type":"integer","description":"超时毫秒数,默认 30000,范围 1000-600000"}},"required":["cmd"]})",
        [](const std::string& argument, ToolContext& ctx)
        { return shell_tool().execute(argument, ctx); }));

    // 文件读写:优先于 run_shell,避免拼 echo / 重定向带来的转义问题
    out.push_back(make_entry(
        "read_file",
        "读取本地文本文件,返回带行号的内容。每行开头的 \"行号| \" "
        "和文件头部的元信息只是定位用,不属于文件内容。支持分段读:offset 指定起始行(从 1 "
        "开始),limit 指定最多读多少行。单次返回内容最多 32KB,超了会截断并提示用 offset 继续",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"offset":{"type":"integer","description":"起始行号,从 1 开始,默认 1"},"limit":{"type":"integer","description":"最多读多少行,默认 2000,上限 5000"}},"required":["path"]})",
        plain(IO::tool_read_file)));

    out.push_back(make_entry(
        "write_file",
        "把文本写入本地文件,默认覆盖原内容;父目录不存在会自动创建。整文件重写用这个,"
        "局部改动请用 "
        "edit_file",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"content":{"type":"string","description":"要写入的完整内容"},"append":{"type":"boolean","description":"true 表示追加到文件末尾,默认 false表示覆盖"}},"required":["path","content"]})",
        plain(IO::tool_write_file)));

    out.push_back(make_entry(
        "edit_file",
        "局部修改文件:把 old_text 原样替换成 new_text。old_text "
        "必须与文件内容完全一致(含缩进和换行),默认要求唯一匹配",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"old_text":{"type":"string","description":"要被替换的原文片段,必须与文件内容完全一致"},"new_text":{"type":"string","description":"替换后的新内容,留空表示删除"},"replace_all":{"type":"boolean","description":"true 表示替换所有匹配处,默认 false表示 要求唯一匹配"}},"required":["path","old_text","new_text"]})",
        plain(IO::tool_edit_file)));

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
