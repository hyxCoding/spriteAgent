# 架构

## 分层

依赖只向下,不允许反向:

| 层 | 职责 | 不做什么 |
| --- | --- | --- |
| `common/` | `Result`、`ToolSpec`、编码、文本、文件、base64、HTTP、日志等通用设施 | 不含任何业务概念 |
| `image/` | 图像读写与精灵表运算 | 不解析工具参数、不写业务日志 |
| `message/` | 上下文消息与 JSON 编解码 | 不掺协议字段 |
| `adapter/` | LLM 协议接口与编解码 | 只收发报文,不执行工具、不管理上下文 |
| `index/` | 工作目录图片与帧集索引 | 不感知工具层 |
| `db/` | 会话与上下文持久化 | 不拼协议报文 |
| `tools/` | 工具表、内置工具注册表与各工具实现 | 不做图像算法,不判策略 |
| `mcp/` | MCP 会话、传输、全局注册表 | 不感知 `Agent` |
| `agent` | 上下文、轮次循环、工具表装配、压缩 | 不拼协议报文 |
| `config/` | 读取 `config.json` 并装配 `Agent` / `McpRegistry` | 不承载运行期状态 |

`common/` 是最底层,各层共享 `Result` 等基础类型。

## 模块

### adapter

按**模态**切接口:`IChat`(多轮对话 + 单轮看图)和 `IImageGen`(文生图 / 图生图)。
同一协议下不同模态共享 `wire` 里的传输、鉴权、错误处理;协议缺某个模态时工厂返回 `nullptr`,
调用方据此提前提示「当前模型不支持」。目前只实现 OpenAI 协议,其他协议的配置可解析但工厂返回 `nullptr`。
`src/adapter/openai/` 是内部实现(`src` 为 PRIVATE include):
`codec` 负责消息 ↔ 线格式,`wire` 负责发请求、判状态码、解析 JSON、探错误体。

### index

`file_index::FileIndex` 管一个工作目录的图片与帧集索引,落在 `<root>/.spriteAgent/index.db`。
只依赖 `common` 和 `image`,不认识工具层;`tools` 通过 `ToolContext::index` 使用,不 include SQLite。
表结构、落点与读写流程见 [DATABASE.md](DATABASE.md)。

### tools

工具是**不可变模板**:`shared_ptr<const ToolEntry>`,多个 `Tools` 实例共享同一份。
内置工具的**定义**归 `ToolRegistry`(进程级单例),MCP 的归 `McpRegistry`;
`Tools` 只存和查,拼装由 `Agent::refresh_tools` 在每次 `run` 开头重建(内置 + MCP 当前快照)。

`ToolContext` 随调用栈传递,不是 `Tools` 的成员;
取消与超时只在 `Tools::execute` 入口检查一次,工具实现里不再各自判断。

### mcp

`ITransport` 提供 start / request / notify / close 四个动作和 `alive()` 状态查询,
HTTP 与将来的 stdio 共用同一套会话逻辑。

`McpRegistry` 是进程内唯一的连接池:`Entry::tools` 是「加载了什么」,`cfg.enabled` 是「放不放行」。
连网都走 `reload()`:`load()` 只在没有缓存时调用它,`add_server` / `update_server` 也会立刻触发一次;
`tool_entries()` 现拼现给,按 `enabled` 过滤并剔除连接挂掉的。设计取舍见 [DECISIONS.md](DECISIONS.md)。

### agent

一轮 `run` 的流程:

1. 同步工作目录索引;首次插入系统提示词,用户输入进上下文
2. 重建工具表(内置 + MCP 现拼)
3. 造一份 `ToolContext`(整轮复用)
4. 压缩上下文 → 组请求 → 发请求 → 执行工具 → 结果写回
5. 返回最后一条 assistant 文本

上下文压缩在 `Agent::needCompaction` 判定后触发,三种策略按顺序命中即止;
三者分别覆盖轮次、工具调用量和整段压缩三种体积来源,细分档收益很小:

| 条件 | 处理 |
| --- | --- |
| 轮次 > 3 | 保留最近 3 轮 user 起的原文,更早的压成摘要 |
| 工具调用 > 6 | 保留最近 6 次往返,当前 user 指令单独保住 |
| 都不满足 | 整段压成摘要,只留最后一条 user 当落脚点 |

重组顺序固定为 `system + 摘要 + 当前指令 + 尾部原文`:摘要在前、指令在后,模型更容易抓住当前该做什么。

## 约定

**业务失败用 `Result<T>`。** 失败分类见 `Err`;模型与对端参数一律走 `json_util` 的严格接口,
第三方库异常在封装层捕获。

**错误前缀只在 Agent 加。** 工具和 MCP 的 `detail` 不带 `"错误:"`,
写回 `role=tool` 消息时统一加一次。

**上下文只有纯文本。** 图片数据不进历史,只留索引 ID。

**平台细节不外泄。** 代码页、中文路径、UTF-8 截断全在 `encoding` 里,
逻辑代码不出现 `MultiByteToWideChar` / `CP_ACP` / `u8path`。

## 测试

`tests/test_core.cpp` 覆盖纯逻辑、本地文件 I/O、图像像素运算。
不覆盖网络、模型推理、`Agent::run`、控制台输入 —— 这些需要外部条件,
失败原因和逻辑错误混在一起反而难定位。

`cli/` 和 `gui/` 都不测。
