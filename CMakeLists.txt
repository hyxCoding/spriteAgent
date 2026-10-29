cmake_minimum_required(VERSION 3.20)
project(spriteAgent VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ========== 字符集 ==========
# 源码统一 UTF-8(无 BOM)。不显式指定时 MSVC 按系统 ANSI 代码页解析源文件、
# 并按 ANSI 生成窄字符串字面量,换到非 UTF-8 的机器上就乱码。
# 必须放在 add_executable 之前:add_compile_options 只对之后创建的目标生效。
if(MSVC)
    add_compile_options(/utf-8)
else()
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

# ========== 选项 ==========
option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(BUILD_TESTS "Build tests" ON)
option(BUILD_EXAMPLES "Build examples" ON)

# ========== 可执行文件 ==========
add_executable(spriteAgent
    src/main.cpp
    src/encoding.cpp
    src/command/command.cpp
    src/image/image.cpp
    src/image/image_stitcher.cpp
    src/message/message.cpp
    src/tools/tools.cpp
    src/tools/calculator.cpp
    src/tools/io_tools.cpp
    src/tools/image_tool.cpp
    src/tools/process_runner.cpp
    src/tools/shell_policy.cpp
    src/tools/shell_tool.cpp
    src/agent.cpp
    src/llm_client.cpp
)

# ========== 第三方库 ==========
include(cmake/ThirdParty.cmake)

# ========== 警告 ==========
include(cmake/CompilerWarnings.cmake)

# ========== Sanitizers ==========
include(cmake/Sanitizers.cmake)

target_include_directories(spriteAgent PUBLIC
    ${CMAKE_SOURCE_DIR}/include
)
target_include_directories(spriteAgent PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)
target_compile_options(spriteAgent PRIVATE ${PROJECT_WARNINGS})