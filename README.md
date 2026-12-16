# spriteAgent

C++20 图像处理智能体。对接 OpenAI协议,内置图像工具,
可挂 MCP server,上下文超长时自动压缩。

## 构建

Windows + MSVC,单配置生成器(NMake / Ninja),依赖全部预置在本地目录。

```bash
cmake --preset cli-debug          # 生成 build/cli/debug
cmake --build --preset cli-debug
ctest --preset cli-debug
```

预设：`cli-debug` / `cli-release` / `cli-asan` / `cli-ubsan` / `cli-asan-ubsan`，
以及 Qt 界面版的 `gui-debug` / `gui-release`。
`CMakePresets.json` 里的 `cl.exe` / Qt / Ninja 是本机绝对路径,换机器时改那里。

### GUI 与 CLI

同一份源码有两个前端,各自用独立构建目录,缓存不互相污染:

| 入口 | 前端 | 构建目录 |
| --- | --- | --- |
| Qt Creator | GUI | `build/gui/debug`(选 `gui-debug` 预设) |
| VSCode | CLI | `build/cli/debug`(`.vscode/settings.json` 已固定 `cli-debug`) |

不指定 `SPRITEAGENT_FRONTEND` 时默认 `auto`:找得到 Qt6 就构建 GUI(窗口版 `spriteAgent.exe`),
找不到就构建 CLI。VSCode 的预设显式传 `cli`,Qt Creator 的套件会自动把 Qt6 带进来。
GUI 需要 MSVC 工具链(third_party 的 OpenSSL 是 MSVC 版),Qt Creator 里请选 MSVC2022 套件或 `gui-debug` 预设。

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
./build/cli/debug/spriteAgent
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
- `vision` / `image_gen` 同理,不写就跟随 `chat`。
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

硬编码在 `cli/include/prompts.hpp`(`kSystem`),改它要重新编译。

## 命令

| 命令 | 说明 |
| --- | --- |
| `/?` | 帮助 |
| `/models` | 列出全部模型及序号 |
| `/model <序号>` | 切换模型 |
| `/cd <目录>` | 切换工作目录,图片工具的根 |
| `/pwd` | 显示当前工作目录 |
| `/mcp` | 查看 server 状态与工具数 |
| `/mcp on\|off <名字>` | 启用 / 停用某个 server(不重连) |
| `/mcp reload [名字]` | 重连并重拉工具列表 |
| `/mcp tools` | 列出已注入的 MCP 工具名 |
| `/tools` | 列出内置工具及开关 |
| `/tools on\|off <名字>` | 启用 / 停用某个内置工具 |
| `/sessions` | 列出历史会话 |
| `/resume <id>` | 切到某个会话,打印历史、恢复上下文和工作目录 |
| `/new` | 开新会话,清空当前上下文 |
| `/delete <id>` | 删除某个会话(不可恢复) |
| `/exit` | 退出 |

运行中按 Ctrl-C 取消当前这一轮:已完成的工具副作用不回退,这一轮的 QA 不落库、
上下文整份回滚。提示符处按 Ctrl-C 直接退出进程。

## 内置工具

| 分类 | 工具 |
| --- | --- |
| 索引 | `index_list`、`index_get`、`index_set_description` |
| 计算 | `calculator_add` |
| 图像 | `image_resize`、`image_trim`、`image_stitch`、`image_split_frames` |
| 多模态 | `recognize_image`、`generate_image` |
| 交互 | `ask_user`、`report_summary`(靠上层注入) |

用 `/tools` 查看当前开关,`/tools off <名字>` 关掉后下一轮不再发给模型。

## 工作目录与索引

工作目录由 `/cd <目录>` 指定,`/pwd` 查看当前值;相对路径按当前工作目录解析。
第一次打开会在里面建 `.spriteAgent/`:

| 路径 | 内容 |
| --- | --- |
| `index.db` | png 索引: ID、相对路径、宽高、描述 |
| `temp_/` | 拆帧时的标注预览图,一张源图一份,不删(方便回看) |

工作目录里还有两个由程序写入的目录:

| 路径 | 内容 |
| --- | --- |
| `generated_images_/` | `generate_image` / `image_stitch` 生成的图 |
| `sprite_anim_frames_/<原图名>/` | `image_split_frames` 拆出来的帧,`<原图名>_01.png` … `_99.png` |

会话库不在这里 —— 它仍然是进程目录下的 `agent.db`。

索引 ID = `<文件名主干>_<相对路径的 fnv1a32 8 位 hex>`,例如 `hero_idle_3f2a1b7c`。
哈希按相对路径算而不是按内容:原地 resize 之后 ID 不变,模型手里那个 ID 一直有效;
同内容不同路径算两个文件、两条记录,各改各的。

新文件走三步:先登记拿 `{ID, 路径}`(宽高记 0)→ 按路径写盘 → 读文件头把宽高补回去。
这样拆帧产物在同一轮里就能拿到 ID,接着被 `image_resize` / `image_stitch` 用。

扫描递归子目录,跳过 `.` 开头的目录和文件,以及 `build` / `node_modules` / `venv` /
`__pycache__` / `dist` / `out`。后缀是 `.png` 但文件头不是 png 的不会被收进来。
每次扫描都读文件头同步宽高,原地 resize 之后索引里的尺寸也跟着变。


## 目录

```
include/
  common/    无业务语义的公共设施:Result、ToolSpec、编码、文本、文件、base64、HTTP
  adapter/   LLM 适配层:领域类型、模态接口、工厂
  message/   上下文消息与存取
  image/     图像运算
  index/     工作目录 png 索引(SQLite)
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
./scripts/check.sh           # clang-tidy,需要先 cmake --preset cli-debug
```

clang-format 固定 23.1.4,跨版本会改变嵌套初始化列表的排版。

## 文档

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — 分层、依赖规则、关键设计
- [docs/DECISIONS.md](docs/DECISIONS.md) — 设计决策与取舍
