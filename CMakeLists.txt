cmake_minimum_required(VERSION 3.20)
project(spriteAgent VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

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