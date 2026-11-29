cmake_minimum_required(VERSION 3.20)
# 本项目源码只有 C++,但 curl 是纯 C 项目(ThirdParty.cmake 里 add_subdirectory 从源码编)。
# 顶层显式声明 C 语言,不依赖 curl 子目录 project() 里再去 enable_language(C) ——
# 那样在部分生成器上会出 "C compiler identification is unknown"。
project(spriteAgent VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ========== 字符集 ==========
# 源码统一 UTF-8(无 BOM)。不显式指定时 MSVC 按系统 ANSI 代码页解析源文件、
# 并按 ANSI 生成窄字符串字面量,换到非 UTF-8 的机器上就乱码。
# 必须在 add_executable / add_library 之前:add_compile_options 只对之后创建的目标生效。
if(MSVC)
    add_compile_options(/utf-8)
else()
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

# ========== 输出目录 ==========
# 主程序和测试放到 build/<preset>/ 下同一个目录。
# 好处是 libssl / libcurl 这些运行时依赖只拷一份,两边的 exe 都能找到;
# 否则 tests/ 子目录里的测试 exe 会因为找不到 DLL 而起不来。
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# ========== 选项 ==========
option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(BUILD_TESTS "Build tests" ON)
option(BUILD_EXAMPLES "Build examples" ON)

# ========== 核心库 ==========
# main.cpp 之外的全部源文件编成一个静态库,让可执行文件和测试链接同一份实现。
# 如果像以前那样直接列在 add_executable 里,测试目标拿不到这些符号,
# 只能把源文件再列一遍 —— 两份清单迟早会不一致。
add_library(spriteAgent_core STATIC
    # ---------- 基础层 ----------
    # 无业务语义的公共设施:返回值、编码、文本、文件、base64、HTTP。
    # 工具层 / MCP 层 / 适配层都只往下依赖它,不互相依赖
    src/common/encoding.cpp
    src/common/log.cpp
    src/common/text.cpp
    src/common/file_io.cpp
    src/common/base64.cpp
    src/common/image_format.cpp
    src/common/http_client.cpp
    # ---------- 领域层 ----------
    src/image/image.cpp
    src/image/sprite.cpp
    src/message/message.cpp
    src/db/history_db.cpp
    src/tools/tools.cpp
    src/tools/tool_registry.cpp
    src/tools/calculator.cpp
    src/tools/io_tools.cpp
    src/tools/image_tool.cpp
    src/tools/interaction_tool.cpp
    src/tools/process_runner.cpp
    src/tools/shell_policy.cpp
    src/tools/shell_tool.cpp
    src/agent.cpp
    src/llm_client.cpp
    src/llm_config.cpp
    # ---------- 适配层 ----------
    src/adapter/wire.cpp
    src/adapter/factory.cpp
    src/adapter/openai/codec.cpp
    src/adapter/openai/chat.cpp
    src/adapter/openai/image.cpp
    # ---------- MCP ----------
    # 传输和会话是分开的:以后加 stdio 只多一个 transport_stdio.cpp,
    # client / registry 一行不用改
    src/mcp/transport_http.cpp
    src/mcp/mcp_types.cpp
    src/mcp/mcp_client.cpp
    src/mcp/mcp_registry.cpp
)

# ========== CLI 层 ==========
# 进程边界上的东西都归这里:argv、配置文件读取、控制台 IO、斜杠命令、日志落盘。
# 目录独立在 cli/,和 include/ src/ 平级,物理上把界面层和核心层隔开。
# 依赖方向单向:cli -> core。cli 的头文件搜索路径只挂在 spriteAgent_cli 上,
# core 不链接它,所以核心层反向 include 会直接编不过,比靠代码约定 grep 更硬。
add_library(spriteAgent_cli STATIC
    cli/src/command.cpp
    cli/src/config.cpp
)

# PUBLIC:可执行文件要 include command.hpp / config.hpp 才编得动 main.cpp
target_include_directories(spriteAgent_cli PUBLIC
    ${CMAKE_SOURCE_DIR}/cli/include
)

target_link_libraries(spriteAgent_cli PUBLIC spriteAgent_core)

# ========== 可执行文件 ==========
add_executable(spriteAgent
    cli/src/main.cpp
)

target_link_libraries(spriteAgent PRIVATE spriteAgent_cli)

# ========== 第三方库 ==========
# 依赖挂在 spriteAgent_core 上(见 ThirdParty.cmake),链接它的目标自动继承
include(cmake/ThirdParty.cmake)

# 运行时 DLL 拷到 spriteAgent.exe 旁边。测试目标在 tests/CMakeLists.txt 里
# 依赖同一个目标,两边共用一份拷贝
add_dependencies(spriteAgent spriteagent_runtime_dlls)

# ========== 警告 ==========
include(cmake/CompilerWarnings.cmake)

# ========== Sanitizers ==========
include(cmake/Sanitizers.cmake)

target_include_directories(spriteAgent_core PUBLIC
    ${CMAKE_SOURCE_DIR}/include
)
target_include_directories(spriteAgent_core PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

# 两个目标都按项目警告级别编。可执行文件别漏掉,否则 main.cpp 是裸编的,
# 库里 0 warning、main 里攒一堆没人管
target_compile_options(spriteAgent_core PRIVATE ${PROJECT_WARNINGS})
target_compile_options(spriteAgent_cli  PRIVATE ${PROJECT_WARNINGS})
target_compile_options(spriteAgent      PRIVATE ${PROJECT_WARNINGS})

# ========== 测试 ==========
# enable_testing() 必须在顶层调,否则 build 根目录下不会生成 CTestTestfile.cmake,
# ctest 和 CMakePresets.json 里的 testPresets 都用不了
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
