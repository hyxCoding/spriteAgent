# spriteAgent

精灵表编辑智能体核心库。对接 OpenAI 协议，支持文本对话、图像识别与生成，内置常用图像处理工具；
可挂载 MCP server，上下文超长时自动压缩。

本项目主要用于解决精灵表各帧偏移不一致导致动画不连贯的问题，仅支持带 alpha 通道的 PNG 格式精灵表，核心流程如下：

1. 选择要修复的精灵表。

   ![示例精灵表](docs/assets/example-source.png)

2. 按 alpha 通道提取包围盒，由视觉模型合并同一帧的碎块。

   ![包围盒预览图](docs/assets/example-bounds.png)

3. 计算帧间重叠率，由模型微调每帧偏移。

   ![重叠预览图](docs/assets/example-overlap.png)

对于粒子特效等过于复杂的精灵表，处理能力有限。

## 构建

需要 CMake 3.20+ 和支持 C++20 的编译器。核心库目标为 `spriteAgent_core`，
单元测试目标为 `test_core`（`BUILD_TESTS=ON` 时启用）：

```bash
cmake -B build -DBUILD_TESTS=ON
cmake --build build
ctest --test-dir build
```

### 第三方依赖

各库路径集中在 `cmake/ThirdParty.cmake` 开头（每库一个 `CACHE PATH` 变量），
可直接修改，也可用 `-D<变量名>=...` 覆盖；缺文件会在 configure 阶段报出具体路径。

- stb_image - v2.30
- stb_image_write - v1.16
- nlohmann/json - v3.12.0
- libcurl - v8.23.0
- OpenSSL - v3.5.8
- SQLiteCpp - v3.4.0
- GoogleTest - v1.18.0

## 配置

核心库通过 `config::load_config` 读取 `config.json`（默认文件名，可用 `ConfigPaths` 修改）：

```json
{
  "llm": {
    "chat": 1,
    "vision": 1,
    "image_gen": 1,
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

- `llm` 段必需；`mcp` 段可省，省了就是不启用 MCP。
- `chat` 指定主对话用第几条模型（从 1 开始）。
- `vision` / `image_gen` 同理，不写就跟随 `chat`。**生图必须显式写 `image_gen`**，否则会用对话模型去生图。
- `context` 单位是 token（默认 131072），`compact_ratio` 是压缩触发比例。
- `stream` 设为 `true` 时走 SSE 流式输出，思考过程通过回调交给上层。
- `protocol` 可解析 `OpenAI` / `Anthropic` / `Gemini`（大小写不敏感，空串按 `OpenAI`）；目前仅实现 OpenAI 协议。
- `image_return`：`base64` 或 `url`，写错在发请求前报错。
- 其余字段（temperature、max_tokens、top_p、seed……）整份原样并进请求体；
  与代码生成的字段重名会直接报错，不静默覆盖。
- 系统提示词不在配置里，由调用方通过 `Agent::set_system_prompt` 设置。

### MCP

`type` 目前只实现 `http`（Streamable HTTP）；`stdio` 配置会被跳过。
工具以 `mcp__<server>__<tool>` 的名字注册给模型。
`enabled` 只决定这批工具进不进工具表，不重连；连接失败或中断后用 `reload()` 重新加载。

## 内置工具

| 分类 | 工具 |
| --- | --- |
| 索引 | `index_list`、`index_get`、`index_set_description` |
| 计算 | `calculator_add` |
| 图像 | `image_resize`、`image_check_bounds`、`image_split_frames`、`image_compare_frames`、`image_adjust_frames`、`image_stitch` |
| 多模态 | `recognize_image`、`generate_image` |
| 交互 | `ask_user`、`report_summary`（靠上层注入） |

## 工作目录与索引

`FileIndex` 按工作目录管理图片与帧集索引，第一次打开会在其中创建 `.spriteAgent/`：

| 路径 | 内容 |
| --- | --- |
| `index.db` | 普通图片与帧集索引：ID、相对路径、宽高、描述、帧集元数据与偏移 |
| `temp_/` | 预览图（拆帧标注预览、帧间叠加预览），不自动删 |
| `frame_sets_/<源图 id>/` | `image_split_frames` 拆出来的帧，`01.png` … `99.png` |

工作目录里还会生成 `generated_images_/`（`generate_image` / `image_stitch` 的产物）；
会话库由 `HistoryDb` 另行管理，文件名由调用方传入（前端默认使用 `agent.db`）。

图片工具只接受索引 ID：普通图片 ID 由相对路径生成，帧集 ID 为 `set_<源图 id>`。
表结构、落盘流程与扫描规则见 [docs/DATABASE.md](docs/DATABASE.md)。

## 目录

```
include/    核心库公开头文件，按模块分目录（common/、adapter/、message/、image/、index/、tools/、mcp/、db/、config/）
src/        对应实现；adapter/openai 下是协议编解码
cmake/      第三方依赖、编译警告、Sanitizer 配置
scripts/    format / check / test 脚本
tests/      googletest 单元测试
docs/       文档与示例图（docs/assets/）
```

## 开发

```bash
./scripts/format.sh
BUILD_DIR=build ./scripts/check.sh
```

`check.sh` 需要已有编译数据库（上一步 `cmake -B build` 会生成）。
clang-format 固定 23.1.4，跨版本会改变嵌套初始化列表的排版。

## 文档

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — 分层、依赖规则、关键设计
- [docs/DATABASE.md](docs/DATABASE.md) — 会话库与工作目录索引的表结构
- [docs/DECISIONS.md](docs/DECISIONS.md) — 设计决策与取舍
- [docs/FRONTENDS.md](docs/FRONTENDS.md) — 前端构建、运行与命令
