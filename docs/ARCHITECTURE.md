# 架构

## 分层

依赖只向下,不允许反向:

```
        main / Command
              │
            Agent ──────────────┐
              │                 │
   ┌──────────┼──────────┐      │
 tools      mcp       message   │
   │          │           │     │
   └──────────┴───────────┴─────┴──> adapter ──> common
```

| 层 | 职责 | 不做什么 |
| --- | --- | --- |
| `common/` | `Result`、`ToolSpec`、编码、文本、文件、base64、HTTP | 不含任何业务概念 |
| `adapter/` | LLM 领域类型、模态接口、协议实现、工厂 | 不知道工具和上下文 |
| `message/` | 上下文消息与落盘格式 | 不掺协议字段 |
| `image/` | 像素运算(读、写、缩放、裁剪、拼接) | 不解析参数、不写业务日志 |
| `tools/` | 工具表 + 内置工具注册表 + 各工具实现 | 不做图像算法,不判策略 |
| `mcp/` | MCP 会话、传输、全局注册表 | 不感知 Agent |
| `agent` | 上下文、轮次循环、工具表装配、压缩 | 不拼协议报文 |

`common/` 是最底层:工具层和 MCP 层都需要 `Result` 和 `ToolSpec`

## 模块

### adapter

按**模态**切接口,不按协议切:

- `IChat`:多轮对话 + 单轮看图
- `IImageGen`:文生图 / 图生图

同一模态在不同协议下的差异由各协议实现吸收;同一协议下的不同模态共享
`wire` 里的传输、鉴权、错误处理。协议缺某个模态时工厂返回 `nullptr`,
调用方据此提前提示「当前模型不支持」,不用等请求发出去才失败。

`src/adapter/openai/` 是内部实现(`src` 是 PRIVATE include 目录,库外看不到):
`codec` 负责消息 ↔ 线格式,`wire` 负责发请求、判状态码、解析 JSON、探错误体。

### index

`file_index::FileIndex` 管一个工作目录的 png 索引,落在 `<root>/.spriteAgent/index.db`。
依赖方向单向:`index` 只往下用 `common`(编码 / png 后缀 / `Image::read_size`),
不认识工具层;`tools` 通过 `ToolContext::index` 拿一个裸指针,
不 include SQLite,也不知道库在哪。

`id` 由相对路径算出,`id -> 绝对路径` 的换算只发生在工具入口一处(`locate`)。
**新文件落在哪也在这里定**:`register_image` 给 `generated_images_/<name>.png`,
`register_frames` 给 `sprite_anim_frames_/<源图主干>/<主干>_NN.png`,工具只按返回的路径写。
写盘前登记拿 ID、
写完 `update_size` 补宽高,不依赖下一轮扫描 —— 扫描只负责同步外部改动。

### tools

工具是**不可变模板**:`shared_ptr<const ToolEntry>`,多个 `Tools` 实例共享同一份,
不复制任何 `std::function`。

内置工具的**定义和开关**归 `ToolRegistry`(进程级单例),MCP 的归 `McpRegistry`。
`Tools` 只负责存和查,不知道工具从哪来 —— 拼装是 `Agent::refresh_tools` 的事。

工具表归 **Agent 所有**,不是单例 —— 每次 `run` 开头按当前开关和 MCP 状态重建一份。

`ToolContext` 随调用栈传递,不是 `Tools` 的成员:工具表只负责存和查,
取消标志、超时、模型和回调都是每次调用的环境。

取消与超时只在 `Tools::execute` 入口检查一次,工具实现里不再各自判断。

### mcp

`ITransport` 只认四个动作(start / request / notify / close),
HTTP 与将来的 stdio 共用同一套会话逻辑。

`McpRegistry` 是进程内唯一的连接池。只有两个真相:
`Entry::tools` 是「加载了什么」,`cfg.enabled` 是「放不放行」。

`reload()` 是唯一连网的地方,`load()` 只是「没加载过才拉」的包装;
`add` / `update` 之后立刻拉那一个。
`tool_entries()` 是纯函数,现拼现给 —— 按 `enabled` 过滤、剔除连接挂掉的,
不缓存聚合结果,也就没有脏标记,不存在「漏置脏」这类状态 bug。

所以 `enable` / `disable` 只是翻一个开关,
只决定这批工具进不进工具表。`tools` 是 `optional`,
`nullopt` 表示还没加载成功。

工具 entry 的执行体只捕获 server 名和工具原名,不捕获 client 指针 ——
server 停用后按名查不到,自然返回失败,不会打到已脱管的连接上。

### agent

一轮 `run` 的流程:

1. 首次插入系统提示词;用户输入进上下文
2. 重建工具表(内置 + MCP 现拼)
3. 造一份 `ToolContext`(整轮复用)
4. 压缩上下文 → 组请求 → 发请求 → 执行工具 → 结果写回
5. 返回最后一条 assistant 文本

上下文压缩在 `LLMClient` 判定 `needCompaction` 后触发,三种策略按顺序命中即止:

| 条件 | 处理 |
| --- | --- |
| 轮次 > 3 | 保留最近 3 轮 user 起的原文,更早的压成摘要 |
| 工具调用 > 6 | 保留最近 6 次往返,当前 user 指令单独保住 |
| 都不满足 | 整段压成摘要,只留最后一条 user 当落脚点 |

重组顺序是 `system + 摘要 + 当前指令 + 尾部原文`,摘要在前、指令在后。

## 约定

**不抛异常。** 所有可能失败的操作返回 `Result<T>`,失败分类见 `Err`。
参数来自模型、响应对端,形状都不可信,取值一律走 `json_util` 的 `bool` 接口。

**错误前缀只在 Agent 加。** 工具和 MCP 返回的 `detail` 不带 `"错误:"`,
写回 `role=tool` 消息时统一加一次,模型靠它区分成功与失败。

**上下文只有纯文本。** 图片数据不进历史,只留索引 ID。
所以上下文体积只跟文字量有关,换协议、换模型都不用重新编码历史。

**平台细节不外泄。** 代码页、中文路径、UTF-8 截断全在 `encoding` 里,
逻辑代码不出现 `MultiByteToWideChar` / `CP_ACP` / `u8path`。

## 测试

`tests/test_core.cpp` 覆盖纯逻辑、本地文件 I/O、图像像素运算。
不覆盖网络、模型推理、`Agent::run`、控制台输入 —— 这些需要外部条件,
失败原因和逻辑错误混在一起反而难定位。

`cli/` 整个不测:它只是调用方(进程边界),主体是 `include/` + `src/`。
测试目标刻意不链接 `spriteAgent_cli`,连它的头文件搜索路径都拿不到,
想写也写不了。
