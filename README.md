# spriteAgent

C++17 命令行 AI 代理。对接 OpenAI / Anthropic / Gemini 协议,内置文件、Shell、图像工具,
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
| `onnxruntime-win-x64-1.19.0/` | 1.19.0 | u2net 去背景 |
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
| `config.json` | 是 | 模型列表与启用项 |
| `system_prompt.json` | 是 | 主代理系统提示词 |
| `subagent_system_prompt.json` | 否 | 子代理系统提示词 |
| `mcp.json` | 否 | MCP server 列表,不存在即不启用 |
| `models/u2netp.onnx` | 否 | `image_remove_bg` 需要 |

### config.json

```json
{
  "use": 1,
  "configs": [
    {
      "base_url": "https://api.example.com/v1",
      "model": "deepseek-ai/DeepSeek-V3",
      "api_key": "sk-xxx",
      "protocol": "OpenAI",
      "context_length": 128,
      "compaction_threshold": 0.9,
      "image_gen_return_kind": "base64"
    }
  ]
}
```

- `use` 指定启用第几条(从 1 开始),运行期用 `/switch_model` 切换。
- `context_length` 单位是 **K**,`128` 表示 128×1024 token。
- `protocol`:`OpenAI` / `Anthropic` / `Gemini`,大小写不敏感,空串按 OpenAI。
- `image_gen_return_kind`:`base64` 或 `url`,写错在发请求前报错。
- 其余字段(temperature、max_tokens、top_p、seed……)整份原样并进请求体;
  与代码生成的字段重名会直接报错,不静默覆盖。

`system_prompt.json` 形如 `{"system_prompt": "多行文本"}`。

### mcp.json

```json
{
  "mcpServers": {
    "fs": {
      "type": "http",
      "url": "http://127.0.0.1:8000/mcp",
      "headers": { "Authorization": "Bearer xxx" },
      "enabled": true,
      "timeout_ms": 60000
    }
  }
}
```

`type` 目前只实现 `http`(Streamable HTTP);`stdio` 的字段已能解析,传输尚未接入。
工具以 `mcp__<server>__<tool>` 的名字注册给模型。

## 命令

| 命令 | 说明 |
| --- | --- |
| `/help` | 帮助 |
| `/list` | 列出全部模型及序号 |
| `/switch_model <序号>` | 切换模型 |
| `/switch_conversation <路径>` | 用文件里的对话替换当前上下文 |
| `/save_conversation <路径>` | 保存当前上下文 |
| `/clear_context` | 清空上下文 |
| `/mcp` | 查看 server 状态与工具数 |
| `/mcp reload` / `tools` / `enable\|disable <名字>` | MCP 管理 |
| `/exit` | 退出 |

## 内置工具

| 分类 | 工具 |
| --- | --- |
| 计算 | `calculator_add` |
| 文件 | `read_file`、`write_file`、`edit_file` |
| Shell | `run_shell` |
| 图像 | `image_info`、`image_convert`、`image_convert_rgba`、`image_crop`、`image_resize`、`image_trim`、`image_remove_bg`、`image_stitch` |
| 多模态 | `recognize_image`、`generate_image` |
| 代理 | `spawn_subagent`(仅主代理) |

图像编辑类工具省略 `out_path` 就覆盖原图;写盘走「临时文件 → 删旧 → 改名」,失败时原图仍在。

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
