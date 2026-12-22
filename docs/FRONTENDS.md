# 前端

核心库之上有两个前端，各自使用独立构建目录，缓存不互相污染：

| 前端 | 目录 | 预设 |
| --- | --- | --- |
| Qt 界面 | `gui/` | `gui-debug` / `gui-release` |
| 命令行 | `cli/` | `cli-debug` / `cli-release` / `cli-asan` / `cli-ubsan` / `cli-asan-ubsan` |

各预设使用独立构建目录，具体见 `CMakePresets.json`（如 `cli-debug` 为 `build/cli/debug`、
`gui-debug` 为 `build/gui/debug`）。
不指定 `SPRITEAGENT_FRONTEND` 时默认 `auto`：找得到 Qt6 就构建 GUI（窗口版 `spriteAgent.exe`），
找不到就构建 CLI。`CMakePresets.json` 是开发预设，其中的编译器、Ninja、Qt 路径与环境相关，
换机器时按实际环境修改，或直接用 CMake 参数配置。GUI 需要 MSVC 工具链（OpenSSL 依赖为 MSVC 版）。

## 命令行（CLI）

以 `cli-debug` 预设为例：

```bash
cmake --preset cli-debug
cmake --build --preset cli-debug
ctest --preset cli-debug
./build/cli/debug/spriteAgent
```

运行前在当前目录准备 `config.json`（字段见 [README](../README.md#配置)）；系统提示词硬编码在
`cli/include/prompts.hpp`。

| 命令 | 说明 |
| --- | --- |
| `/?` | 帮助 |
| `/models` | 列出全部模型及序号 |
| `/model <序号>` | 切换模型 |
| `/cd <目录>` | 切换工作目录，图片工具的根 |
| `/pwd` | 显示当前工作目录 |
| `/mcp` | 查看 server 状态与工具数 |
| `/mcp on\|off <名字>` | 启用 / 停用某个 server（不重连） |
| `/mcp reload [名字]` | 重连并重拉工具列表 |
| `/mcp tools` | 列出当前可用的 MCP 工具名 |
| `/sessions` | 列出历史会话 |
| `/resume <id>` | 切到某个会话，打印历史、恢复上下文和工作目录 |
| `/new` | 开新会话，清空上下文和工作目录 |
| `/clear` | 清屏 |
| `/delete <id>` | 删除某个会话（不可恢复） |
| `/exit` | 退出 |

运行中按 Ctrl-C 取消当前这一轮：已完成的工具副作用不回退，这一轮的 QA 不落库、
上下文整份回滚。提示符处按 Ctrl-C 直接退出进程。

## Qt 界面（GUI）

以 `gui-debug` 预设为例：

```bash
cmake --preset gui-debug
cmake --build --preset gui-debug
```

系统提示词硬编码在 `gui/include/prompts.hpp`；`config.json` 与命令行共用同一套格式。
