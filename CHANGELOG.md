编号:1
日期:2026/10/21
改动:修改Message定义,加入图片和音频数据字段
代价:不支持多模态输出.

编号:2
日期:2026/11/5
改动:把httplib库改为curl库.原有的httplib不被千问网关支持
代价:依赖变多，构建体积变大

编号3：
日期:2026/11/18
改动:删除原有的本地小模型抠图工具,同时移除onnxruntime库
代价:不再支持原生复杂抠图功能

编号:4
日期:2026/11/20
改动:删除image_stitcher.hpp/cpp，相关实现移到image/sprite.hpp/cpp里。
代价:目前没有.

编号:5
日期:2026/11/21
改动:加入思考过程流式输出。http 层加逐块回调,adapter 新增 SSE 增量解析,
主代理边收边打 reasoning_content;正文仍然攒完随 ChatResponse 返回。
代价:需要 config.json 里给模型显式开 stream 才生效;模型不返回思考过程就什么都
看不到,只是白走一遍 SSE 解析。

编号:6
日期:2026/11/22
改动:将精灵表对齐函数改为本地计算图片包围盒+视觉模型对包围盒分类，找出可合并包围盒,解决同一帧
内多个不连通部分问题。删除固定网格分割。
代价:增加了token用量，耗时增加。本地兜底能力变弱。

编号:7
日期:2026/11/25
改动:config.json 与 mcp.json 合并成单个 config.json,分 llm / mcp 两段。
系统提示词从 json 文件改为硬编码在 include/cli/prompts.hpp。
代价:改提示词要重新编译;旧配置文件不兼容,需按新格式重写;
配置文件整体损坏一律致命(原来 mcp.json 坏了只警告)。

编号:8
日期:2026/11/28
改动:抽出ToolRegistry，支持开/关内置工具。mcp server加入load()/reload(),
由调用方决定加载时机,将实现与调用隔离开,方便后续cli/gui开发.
代价:删除了缓存，每次对话都要重建工具表.

编号:9
日期:2026/11/28
改动:加入SQLiteCpp，不再以json格式存储历史对话.
代价:依赖变多，引入了部分异常处理

编号:10
日期:2026/11/29
改动:加入交互工具，包括模型总结，模型提问，命令执行询问等。
代价:依赖上层注入,没注入工具就不可用。

编号:11
日期:2026/11/30
改动:帧对齐拆成两步。image_register_bounds 换成 image_split_frames(只拆帧、逐帧落盘成
<文件名>_01.png…,原图不动),拼接复用已有的 image_stitch。sprite 层新增 split_frames,
只算不写盘,返回帧 + 建议行列数。
代价:一次对齐变成两次工具调用;中间多出 N 个单帧文件,默认放在输入图旁边的 <文件名>_frames/;
拆完不再自动回写原图,要手动调 image_stitch。

编号:12
日期:2026/12/8
改动:这一阶段把程序收成"只看一个工作目录里 png 的精灵表工具"。
1) 只留 png。stb 加 STBI_ONLY_PNG,Image 只写 png 编码器;扩展名判断收敛到入口,
Image::save 不再判。
2) 砍能力。删 run_shell(含 ShellPolicy / ShellTool)、read_file / write_file /
edit_file、ProcessRunner、spawn_subagent、image_crop、image_info。工具数 13 → 12。
3) 锁进工作目录。新增 index_list /
index_get / index_set_description;所有图片工具的io路径都锁死在工作目录内
4) 参数与入口。image_resize 改成 w / h / scale 三个必填(scale=true 按百分比,
200 = 200%);cli 加 /cd <目录> 和 /pwd;sessions 表加 workspace 列,commit_turn 每次
刷新,/resume 恢复上下文后自动 set_workspace,打不开只警告、不挡恢复。
代价:模型看不到文件系统,不能执行命令、读写文本、拆子任务;除 png 外格式全不可用;
文件移走或改名后描述跟着记录一起删;每轮开头对全部已登记 png 读一次文件头;会话记的是
绝对路径,目录改名或挪走后恢复失败,只能 /cd 重设。

编号:13
日期:2026/12/16
改动:加入图形用户界面
代价:构建gui需要引入Qt相关头文件

编号:14
日期:2026/12/20
改动:改进索引系统，用帧集表示一个精灵表拆帧后生成的所有帧，可以修改每一帧在画布上的偏移。
加入图片工具image_compare_frames,通过视觉模型比较不同帧间的偏移，返回对特定帧的偏移的修改建议，
然后调用新增图片工具image_adjust_frames调整特定帧的偏移.
代价:工作流变得复杂，单次任务耗时也变得更长。

编号:15
日期:2026/12/22
改动:删除内置工具开关(/tools)、image_trim及Image::trim,移除examples与无用脚本.第三方库路径改为逐库配置,
精简README与docs.image_compare_frames返回帧重叠率,不调视觉模型;拆帧前会进行简单判断,简单精灵表不调视觉模型.
代价:不再支持运行期开关内置工具和按alpha裁边.