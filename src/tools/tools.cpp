#include "tools/tools.hpp"

#include <iostream>
#include <json.hpp>
#include <memory>
#include <utility>

#include "tools/calculator.hpp"
#include "tools/image_tool.hpp"
#include "tools/io_tools.hpp"
#include "tools/shell_tool.hpp"
#include "tools/tool_context.hpp"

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

// 造一个模板项。构造完就只读,之后各 Tools 实例共享同一个 shared_ptr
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

}  // namespace

nlohmann::json normalize_schema(nlohmann::json schema)
{
    if (!schema.is_object())
        schema = nlohmann::json::object();

    // 协议层和测试都假定这两项存在,缺了就地补上
    if (!schema.contains("type") || !schema["type"].is_string())
        schema["type"] = "object";
    if (!schema.contains("properties") || !schema["properties"].is_object())
        schema["properties"] = nlohmann::json::object();
    return schema;
}

nlohmann::json make_schema(const char* text)
{
    nlohmann::json value = nlohmann::json::parse(text, nullptr, false);
    if (!value.is_object())
    {
        // 注册项是写死在源码里的常量,写错属于编码失误。这里不抛(项目不抛异常),
        // 但要让它出声 —— 静默退化成"无参数工具"比直接崩更难查
        std::cerr << "[工具注册] schema 不是合法的 JSON 对象,已退化为无参数: " << text << "\n";
    }

    return normalize_schema(std::move(value));
}

// 全部内置工具。新增一个工具只改这个函数:一行 push_back,声明和实现都在
// 同一个 ToolEntry 里,不用再去别处同步第二份声明表,也不用动系统提示词
const std::vector<std::shared_ptr<const ToolEntry>>& builtin_templates()
{
    static const std::vector<std::shared_ptr<const ToolEntry>> kTemplates = []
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
            "image_convert",
            "把图片重新编码成另一种格式,目标格式由 out_path 的扩展名决定(png/jpg/bmp/tga)。"
            "省略 out_path 会覆盖原文件",
            R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径,扩展名决定格式。省略则覆盖 path"}},"required":["path"]})",
            plain(ImageTool::image_convert)));

        out.push_back(make_entry(
            "image_convert_rgba",
            "给图片补上 alpha 通道(3 通道 -> 4 通道,alpha "
            "全不透明)。裁边(trim)之前如果图没有 "
            "alpha,需要先做这一步。省略 out_path 会覆盖原图",
            R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
            plain(ImageTool::image_convert_rgba)));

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
            "只保留实际内容的外接矩形。这是拼接图集、帧对齐之前的标准步骤。图片没有 "
            "alpha 时会自动补成 4 通道。省略 out_path 会覆盖原图",
            R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
            plain(ImageTool::image_trim)));

        out.push_back(make_entry(
            "image_stitch",
            "把多张图片按网格拼成一张图集。所有帧共用同一个缩放系数,并按 pivot "
            "锚点对齐,所以播动画时角色不会忽大忽小。out_path 必填",
            R"({"type":"object","properties":{"frames":{"type":"array","description":"帧列表,按从左到右、从上到下依次摆放。每项是图片路径字符串;也可以是 {path,x,y,w,h} 对象,表示先从该图裁出这块矩形再拼","items":{}},"out_path":{"type":"string","description":"输出图集路径,必填"},"rows":{"type":"integer","description":"行数。省略则按帧数自动计算"},"cols":{"type":"integer","description":"列数。省略则按帧数自动计算"},"frame_width":{"type":"integer","description":"单帧格子宽度,省略则取所有帧里最大的宽度"},"frame_height":{"type":"integer","description":"单帧格子高度,省略则取所有帧里最大的高度"},"channels":{"type":"integer","description":"只接受 4:图集必须是 4 通道,所有帧都得带 alpha。省略按 4 处理"},"fill_ratio":{"type":"number","description":"每帧内容最多占格子的比例,0 到 1,默认 0.8"},"pivot_x":{"type":"number","description":"对齐锚点横向位置,0 到 1,默认 0.5 表示居中"},"pivot_y":{"type":"number","description":"对齐锚点纵向位置,0 到 1,默认 1.0 表示脚底;角色动画用 1.0,图标用 0.5"},"auto_trim":{"type":"boolean","description":"拼接前是否自动裁掉每帧四周空白,默认 true"}},"required":["frames","out_path"]})",
            plain(ImageTool::image_stitch)));

        out.push_back(make_entry(
            "image_register_bounds",
            "帧对齐:修一张已经排成网格的精灵图。先按 alpha 把每帧的连通区域分割出来取包围盒,"
            "再按包围盒裁掉多余空白、用统一的缩放系数按 pivot 锚点重拼,结果写回原图。"
            "适合手绘或生图出来的图集里各帧大小不一、位置对不齐的情况。要求 4 通道(带 alpha)",
            R"({"type":"object","properties":{"path":{"type":"string","description":"输入图集路径"},"rows":{"type":"integer","description":"原图网格行数"},"cols":{"type":"integer","description":"原图网格列数"},"frames":{"type":"integer","description":"实际帧数,可以少于 rows*cols"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"},"fill_ratio":{"type":"number","description":"每帧内容最多占格子的比例,0 到 1,默认 0.8"},"pivot_x":{"type":"number","description":"对齐锚点横向位置,0 到 1,默认 0.5 表示居中"},"pivot_y":{"type":"number","description":"对齐锚点纵向位置,0 到 1,默认 1.0 表示脚底;角色动画用 1.0,图标用 0.5"}},"required":["path","rows","cols","frames"]})",
            plain(ImageTool::image_register_bounds)));

        // shell_tool() 是函数内静态实例,得现取,不能直接取成员函数指针
        out.push_back(make_entry(
            "run_shell",
            "在本机执行一条命令,返回合并后的输出和退出码。Windows 走 cmd /c,Linux/macOS 走 /bin/sh "
            "-c",
            R"({"type":"object","properties":{"cmd":{"type":"string","description":"要执行的完整命令行"},"timeout_ms":{"type":"integer","description":"超时毫秒数,默认 30000,范围 1000-600000"}},"required":["cmd"]})",
            [](const std::string& argument, ToolContext&)
            { return shell_tool().execute(argument); }));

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

        return out;
    }();

    return kTemplates;
}

void Tools::add(std::shared_ptr<const ToolEntry> entry)
{
    if (!entry || entry->name.empty())
    {
        std::cerr << "[工具注册] 工具定义为空或没有名字,已跳过\n";
        return;
    }

    // 先把名字取出来:下面 move 之后 entry 就空了
    const std::string name = entry->name;
    const auto inserted = m_tools.emplace(name, std::move(entry)).second;
    if (!inserted)
    {
        std::cerr << "[工具注册] 工具名重复,已保留先注册的那份: " << name << "\n";
    }
}

void Tools::clear()
{
    m_tools.clear();
}

bool Tools::contains(const std::string& name) const
{
    return m_tools.find(name) != m_tools.end();
}

ToolInfos Tools::get_tools() const
{
    ToolInfos out;
    out.reserve(m_tools.size());

    for (const auto& kv : m_tools)
    {
        const ToolEntry& e = *kv.second;
        out.push_back(ToolSpec{e.name, e.description, e.parameters});
    }
    return out;
}

ToolResult
Tools::execute(const std::string& name, const std::string& argument, ToolContext& ctx) const
{
    // 前置检查放在唯一的入口,而不是散进每个工具实现:
    // 1) 已取消 —— 不再启动任何新的副作用
    if (ctx.cancelled != nullptr && ctx.cancelled->load())
    {
        return tool_fail("任务已取消,工具 " + name + " 未执行");
    }

    // 2) 已超时
    if (ctx.out_of_time())
    {
        return tool_fail("已超过本轮截止时间,工具 " + name + " 未执行");
    }

    // 3) 查表。内置工具和 MCP 工具都在同一张表里,没有第二层分派;
    //    子代理的表里本来就没有 spawn_subagent,所以"不许套娃"不需要运行时判断
    const auto it = m_tools.find(name);
    if (it == m_tools.end())
        return tool_fail("找不到工具 " + name);

    return it->second->fn(argument, ctx);
}
