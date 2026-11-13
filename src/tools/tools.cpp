#include "tools/tools.hpp"

#include <json.hpp>
#include <utility>
#include <vector>

#include "agent.hpp"
#include "json_util.hpp"
#include "message/message.hpp"
#include "tools/calculator.hpp"
#include "tools/image_tool.hpp"
#include "tools/io_tools.hpp"
#include "tools/shell_tool.hpp"

using nlohmann::json;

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

// 子代理:同步跑完一整轮 Agent::run,把最终回答当工具结果返回。
// 走的是 Agent(true),也就是 subagent 那套系统提示词 + 更小的轮数上限。
// 子代理拿不到主代理的对话历史,所以 task 必须自包含。
//
// 注意:"子代理不能再申请子代理"目前只靠 subagent 系统提示词约束,
// 代码层没有拦截。以后要硬约束,在 execute 里加一个深度判断即可。
std::string run_subagent(const std::string& argument, const std::function<LLMClient()>& provider)
{
    json j;
    if (!json_util::as_object(argument, j))
        return "错误:参数不是合法 JSON";

    std::string task;
    if (!json_util::get_str(j, "task", task))
        return "错误:缺少字符串字段 task";

    if (task.empty())
    {
        return "错误:task 不能为空";
    }

    if (!provider)
    {
        return "错误:子代理的客户端未配置";
    }

    Agent sub(/*is_subagent=*/true);
    sub.add_client(provider());

    std::string result = sub.run(task);  // 阻塞到子代理跑完
    if (result.empty())
    {
        return "错误:子代理没有返回内容";
    }
    return result;
}

}  // namespace

Tools::Tools() : m_tools()
{
    // 名字只能用字母/数字/下划线(OpenAI 的 function name 规则),所以不用 :: 分隔
    m_tools["calculator_add"] = Entry{
        "对两个整数求和,返回和的字符串形式",
        R"({"type":"object","properties":{"a":{"type":"integer","description":"第一个加数"},"b":{"type":"integer","description":"第二个加数"}},"required":["a","b"]})",
        Calculator::add,
    };

    // 视觉模型由外部注入,走 m_vision_provider(和子代理、生图分开);
    // 捕获 this 的理由同 spawn_subagent
    m_tools["recognize_image"] = Entry{
        "读取本地图片并按要求调用视觉模型处理,返回图片识别结果",
        R"({"type":"object","properties":{"path":{"type":"string","description":"本地图片文件路径"},"requirement":{"type":"string","description":"图片处理要求,例如描述图片内容或识别其中的文字"}},"required":["path","requirement"]})",
        [this](const std::string& argument)
        { return ImageTool::recognize_image(argument, m_vision_provider); },
    };

    // 生图和识图都是"单轮多模态、用完即弃",区别只是一个进图出文、一个出图。
    // 生成结果直接落盘,图片数据不进上下文,上下文里只留 out_path
    m_tools["generate_image"] = Entry{
        "生成或修改图片并保存到本地。给了 image_paths 就是图生图(按这些图改或参考),"
        "不给就是纯文生图。生成的是整张图,不是透明背景的精灵图;要透明背景请再调 "
        "image_remove_bg。输出统一为 png,out_path 必须以 .png 结尾",
        R"({"type":"object","properties":{"prompt":{"type":"string","description":"图片描述,越具体越好:主体、动作、视角、风格、配色、构图"},"image_paths":{"type":"array","items":{"type":"string"},"description":"输入图路径,最多 3 张,只能是 png/jpg/jpeg/webp。给了就是图生图:在这些图的基础上改,或参考它们的风格与构图;不给就是纯文生图"},"out_path":{"type":"string","description":"保存路径,必须以 .png 结尾"},"size":{"type":"string","description":"尺寸,形如 1024x1024 或 1536x1024。省略则用服务端默认"},"background":{"type":"string","description":"背景,transparent 或 opaque。省略则用服务端默认"}},"required":["prompt","out_path"]})",
        [this](const std::string& argument)
        { return ImageTool::generate_image(argument, m_image_gen_provider); },
    };

    // ---------- 图像编辑 ----------
    // 全部约定:省略 out_path 就覆盖 path;覆盖前建议先用 run_shell 复制一份备份。
    // 这些工具只做"调 Image 方法 + 写盘",不做任何算法。
    m_tools["image_info"] = Entry{
        "读取图片的尺寸、通道数、格式和文件大小,不修改文件。裁剪/"
        "缩放之前先用它确认尺寸,否则坐标只能靠猜",
        R"({"type":"object","properties":{"path":{"type":"string","description":"图片文件路径"}},"required":["path"]})",
        ImageTool::image_info,
    };

    m_tools["image_convert"] = Entry{
        "把图片重新编码成另一种格式,目标格式由 out_path 的扩展名决定(png/jpg/bmp/tga)。省略 "
        "out_path 会覆盖原文件",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径,扩展名决定格式。省略则覆盖 path"}},"required":["path"]})",
        ImageTool::image_convert,
    };

    m_tools["image_convert_rgba"] = Entry{
        "给图片补上 alpha 通道(3 通道 -> 4 通道,alpha 全不透明)。裁边(trim)和去背景之前如果图没有 "
        "alpha,需要先做这一步。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
        ImageTool::image_convert_rgba,
    };

    m_tools["image_crop"] = Entry{
        "按像素矩形裁剪图片。坐标原点在左上角,x/y 是矩形左上角,w/h "
        "是宽高,都必须落在图片范围内。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"x":{"type":"integer","description":"裁剪区域左上角横坐标,从 0 开始"},"y":{"type":"integer","description":"裁剪区域左上角纵坐标,从 0 开始"},"w":{"type":"integer","description":"裁剪宽度,单位像素"},"h":{"type":"integer","description":"裁剪高度,单位像素"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path","x","y","w","h"]})",
        ImageTool::image_crop,
    };

    m_tools["image_resize"] = Entry{
        "缩放图片,二选一:给 w + h 缩到指定像素尺寸,或给 scale_x + scale_y "
        "按比例缩放。用最近邻插值,适合像素风;放大普通图片会有锯齿。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"w":{"type":"integer","description":"目标宽度,单位像素,需与 h 同时给出"},"h":{"type":"integer","description":"目标高度,单位像素,需与 w 同时给出"},"scale_x":{"type":"number","description":"横向缩放比例,例如 0.5 表示缩小一半,需与 scale_y 同时给出"},"scale_y":{"type":"number","description":"纵向缩放比例,需与 scale_x 同时给出"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
        ImageTool::image_resize,
    };

    m_tools["image_trim"] = Entry{
        "按 alpha "
        "裁掉四周的透明空白,只保留实际内容的外接矩形。这是拼接图集、帧对齐之前的标准步骤。图片没有 "
        "alpha 时会自动补成 4 通道。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
        ImageTool::image_trim,
    };

    m_tools["image_remove_bg"] = Entry{
        "调用 u2net 模型去掉背景,输出背景透明的 4 通道图。需要 models/u2netp.onnx 存在。CPU "
        "上单张约 0.1-0.3 秒,批量处理会比较慢。省略 out_path 会覆盖原图",
        R"({"type":"object","properties":{"path":{"type":"string","description":"输入图片路径"},"out_path":{"type":"string","description":"输出路径。省略则覆盖 path"}},"required":["path"]})",
        ImageTool::image_remove_bg,
    };

    m_tools["image_stitch"] = Entry{
        "把多张图片按网格拼成一张图集。所有帧共用同一个缩放系数,并按 pivot "
        "锚点对齐,所以播动画时角色不会忽大忽小。out_path "
        "必填。本工具不做抠图,需要透明背景请先对每帧调用 image_remove_bg",
        R"({"type":"object","properties":{"frames":{"type":"array","description":"帧列表,按从左到右、从上到下依次摆放。每项是图片路径字符串;也可以是 {path,x,y,w,h} 对象,表示先从该图裁出这块矩形再拼","items":{}},"out_path":{"type":"string","description":"输出图集路径,必填"},"rows":{"type":"integer","description":"行数。省略则按帧数自动计算"},"cols":{"type":"integer","description":"列数。省略则按帧数自动计算"},"frame_width":{"type":"integer","description":"单帧格子宽度,省略则取所有帧里最大的宽度"},"frame_height":{"type":"integer","description":"单帧格子高度,省略则取所有帧里最大的高度"},"channels":{"type":"integer","description":"3 或 4。省略则任一帧带 alpha 就用 4"},"fill_ratio":{"type":"number","description":"每帧内容最多占格子的比例,0 到 1,默认 0.8"},"pivot_x":{"type":"number","description":"对齐锚点横向位置,0 到 1,默认 0.5 表示居中"},"pivot_y":{"type":"number","description":"对齐锚点纵向位置,0 到 1,默认 1.0 表示脚底;角色动画用 1.0,图标用 0.5"},"auto_trim":{"type":"boolean","description":"拼接前是否自动裁掉每帧四周空白,默认 true"}},"required":["frames","out_path"]})",
        ImageTool::image_stitch,
    };

    m_tools["run_shell"] = Entry{
        "在本机执行一条命令,返回合并后的输出和退出码。Windows 走 cmd /c,Linux/macOS 走 /bin/sh -c",
        R"({"type":"object","properties":{"cmd":{"type":"string","description":"要执行的完整命令行"},"timeout_ms":{"type":"integer","description":"超时毫秒数,默认 30000,范围 1000-600000"}},"required":["cmd"]})",
        [](const std::string& argument) { return shell_tool().execute(argument); },
    };

    // 文件读写:优先于 run_shell,避免拼 echo / 重定向带来的转义问题
    m_tools["read_file"] = Entry{
        "读取本地文本文件,返回带行号的内容。每行开头的 \"行号| \" "
        "和文件头部的元信息只是定位用,不属于文件内容。支持分段读:offset 指定起始行(从 1 "
        "开始),limit 指定最多读多少行。单次返回内容最多 32KB,超了会截断并提示用 offset 继续",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"offset":{"type":"integer","description":"起始行号,从 1 开始,默认 1"},"limit":{"type":"integer","description":"最多读多少行,默认 2000,上限 5000"}},"required":["path"]})",
        IO::tool_read_file,
    };

    m_tools["write_file"] = Entry{
        "把文本写入本地文件,默认覆盖原内容;父目录不存在会自动创建。整文件重写用这个,局部改动请用 "
        "edit_file",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"content":{"type":"string","description":"要写入的完整内容"},"append":{"type":"boolean","description":"true 表示追加到文件末尾,默认 false表示覆盖"}},"required":["path","content"]})",
        IO::tool_write_file,
    };

    m_tools["edit_file"] = Entry{
        "局部修改文件:把 old_text 原样替换成 new_text。old_text "
        "必须与文件内容完全一致(含缩进和换行),默认要求唯一匹配",
        R"({"type":"object","properties":{"path":{"type":"string","description":"文件路径"},"old_text":{"type":"string","description":"要被替换的原文片段,必须与文件内容完全一致"},"new_text":{"type":"string","description":"替换后的新内容,留空表示删除"},"replace_all":{"type":"boolean","description":"true 表示替换所有匹配处,默认 false表示 要求唯一匹配"}},"required":["path","old_text","new_text"]})",
        IO::tool_edit_file,
    };

    // 捕获 this 是为了取 m_subagent_provider;Tools 是单例且禁了拷贝/移动,
    // 实例地址永远不变,不存在悬垂
    m_tools["spawn_subagent"] = Entry{
        "启动一个子代理独立完成一项子任务,阻塞等待它跑完后返回结果文本。"
        "子代理看不到当前对话,任务描述必须自包含(背景、要求、期望产出)",
        R"({"type":"object","properties":{"task":{"type":"string","description":"交给子代理的完整任务描述,需包含足够上下文和明确的期望产出"}},"required":["task"]})",
        [this](const std::string& argument) { return run_subagent(argument, m_subagent_provider); },
    };

    // 导出一份协议无关的工具声明，给适配层直接用.
    for (const auto& kv : m_tools)
    { 
        if(kv.first != "spawn_subagent") {
            m_subagent_tools_info.push_back({kv.first, kv.second.description, kv.second.parameters});
        }
       
    }

    m_tools_info = m_subagent_tools_info;
    auto& subagent_entry = m_tools["spawn_subagent"];
    m_tools_info.push_back({ "spawn_subagent", subagent_entry.description, subagent_entry.parameters });
}

void Tools::set_subagent_provider(std::function<LLMClient()> provider)
{
    m_subagent_provider = std::move(provider);
}

void Tools::set_vision_provider(std::function<LLMClient()> provider)
{
    m_vision_provider = std::move(provider);
}

void Tools::set_image_gen_provider(std::function<LLMClient()> provider)
{
    m_image_gen_provider = std::move(provider);
}

std::string Tools::execute(const std::string& name, const std::string& argument)
{
    auto it = m_tools.find(name);
    if (it != m_tools.end())
    {
        return it->second.fn(argument);
    }
    return "错误:找不到工具 " + name;
}
