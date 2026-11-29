# spriteAgent

C++17 命令行 AI 代理。对接 OpenAI协议,内置文件、Shell、图像工具,
可挂 MCP server,上下文超长时自动压缩。

## 构建

Windows + MSVC,单配置生成器(NMake / Ninja),依赖全部预置在本地目录。

```bash
cmake --preset debug          # 生成 build/debug
cmake --build --preset debug
ctest --preset debug
```

预设:`debug` / `release` / `asan` / `ubsan` / `asan-ubsan`。
`CMakePresets.json` 里的 `cl.exe` 是本机绝对路径,换机器时改用命令行 `-DCMAKE_CXX_COMPILER=`。

### 第三方依赖

路径写死在 `cmake/ThirdParty.cmake`,默认 `D:/third_party`,用 `-DTHIRD_PARTY_DIR=` 覆盖。

| 目录 | 版本 | 用途 |
| --- | --- | --- |
| `stb/` | 最新 | 图片读写(stb_image / stb_image_write) |
| `nlohmann_json/` | 3.12.0 | JSON |
| `curl-8.23.0/` | 8.23.0 | HTTP(从源码编) |
| `openssl-win64-v3.5.8/` | 3.5.8 | curl 的 TLS 后端 |
| `googletest-1.18.0/` | 1.18.0 | 测试 |

缺文件会在 configure 阶段直接报出具体路径。

## 运行

```bash
./build/debug/spriteAgent
```

工作目录下需要:

| 文件 | 必需 | 内容 |
| --- | --- | --- |
| `config.json` | 是 | 模型列表与 MCP server。系统提示词硬编码在 `cli/include/prompts.hpp` |

### config.json

```json
{
  "llm": {
    "chat": 1,
    "models": [
      {
        "base_url": "https://api.example.com/v1",
        "model": "deepseek-ai/DeepSeek-V3",
        "api_key": "sk-xxx",
        "protocol": "OpenAI",
        "context": 131072,
        "compact_ratio": 0.9,
        "image_return": "base64"
      }
    ]
  },
  "mcp": {
    "servers": {
      "fs": {
        "type": "http",
        "url": "http://127.0.0.1:8000/mcp",
        "headers": { "Authorization": "Bearer xxx" },
        "enabled": true,
        "timeout_ms": 60000
      }
    }
  }
}
```

- `llm` 段必需;`mcp` 段可省,省了就是不启用 MCP。
- `chat` 指定主对话用第几条(从 1 开始),运行期用 `/model` 切换。
- `vision` / `image_gen` / `subagent` 同理,不写就跟随 `chat`。
  **生图必须显式写 `image_gen`**,否则会用对话模型去生图。
- `context` 单位是 token(默认 131072),`compact_ratio` 是压缩触发比例。
- `protocol`:`OpenAI` / `Anthropic` / `Gemini`,大小写不敏感,空串按 OpenAI。
- `image_return`:`base64` 或 `url`,写错在发请求前报错。
- 其余字段(temperature、max_tokens、top_p、seed……)整份原样并进请求体;
  与代码生成的字段重名会直接报错,不静默覆盖。

### mcp

`type` 目前只实现 `http`(Streamable HTTP);`stdio` 的字段已能解析,传输尚未接入。
工具以 `mcp__<server>__<tool>` 的名字注册给模型。
`set_servers` 只建连接对象、不连网,。由调用方调 `load()` 来加载;
`enable` / `disable` 只决定这批工具
进不进模型可见的表。连不上或中途断掉的用 `/mcp reload [名字]` 重试。

### 系统提示词

硬编码在 `cli/include/prompts.hpp`(`kSystem` / `kSubagent`),改它要重新编译。

## 命令

| 命令 | 说明 |
| --- | --- |
| `/?` | 帮助 |
| `/models` | 列出全部模型及序号 |
| `/model <序号>` | 切换模型 |
| `/mcp` | 查看 server 状态与工具数 |
| `/mcp on\|off <名字>` | 启用 / 停用某个 server(不重连) |
| `/mcp reload [名字]` | 重连并重拉工具列表 |
| `/mcp tools` | 列出已注入的 MCP 工具名 |
| `/tools` | 列出内置工具及开关 |
| `/tools on\|off <名字>` | 启用 / 停用某个内置工具 |
| `/sessions` | 列出历史会话 |
| `/resume <id>` | 切到某个会话,打印历史并恢复上下文 |
| `/new` | 开新会话,清空当前上下文 |
| `/delete <id>` | 删除某个会话(不可恢复) |
| `/exit` | 退出 |

运行中按 Ctrl-C 取消当前这一轮:已完成的工具副作用不回退,这一轮的 QA 不落库、
上下文整份回滚。提示符处按 Ctrl-C 直接退出进程。

## 内置工具

| 分类 | 工具 |
| --- | --- |
| 计算 | `calculator_add` |
| 文件 | `read_file`、`write_file`、`edit_file` |
| Shell | `run_shell` |
| 图像 | `image_info`、`image_crop`、`image_resize`、`image_trim`、`image_stitch`、`image_register_bounds` |
| 多模态 | `recognize_image`、`generate_image` |
| 交互 | `ask_user`、`report_summary`(靠上层注入) |
| 代理 | `spawn_subagent`(仅主代理,不受 `/tools` 管) |

图像编辑类工具省略 `out_path` 就覆盖原图;写盘走「临时文件 → 删旧 → 改名」,失败时原图仍在。
用 `/tools` 查看当前开关,`/tools off <名字>` 关掉后下一轮不再发给模型。

## 目录

```
include/
  common/    无业务语义的公共设施:Result、ToolSpec、编码、文本、文件、base64、HTTP
  adapter/   LLM 适配层:领域类型、模态接口、工厂
  message/   上下文消息与存取
  image/     图像运算
  tools/     工具表与各工具实现
  mcp/       MCP 客户端与注册表
  agent.hpp  Agent 与上下文压缩
src/         与 include/ 对应的实现;adapter/openai 下是协议编解码
cli/         基于核心层的cli程序
  include/      cli 的头文件
  src/          实现与 main.cpp
tests/       googletest 单元测试
docs/        架构与设计决策
```

## 开发

```bash
./scripts/format.sh          # clang-format,加 -c 只检查
./scripts/check.sh           # clang-tidy,需要先 cmake --preset debug
```

clang-format 固定 23.1.1,跨版本会改变嵌套初始化列表的排版。

## 文档

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — 分层、依赖规则、关键设计
- [docs/DECISIONS.md](docs/DECISIONS.md) — 设计决策与取舍
