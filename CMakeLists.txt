cmake_minimum_required(VERSION 3.20)
# 本项目源码只有 C++,但 curl 是纯 C 项目(ThirdParty.cmake 里 add_subdirectory 从源码编)。
# 顶层显式声明 C 语言,不依赖 curl 子目录 project() 里再去 enable_language(C) ——
# 那样在部分生成器上会出 "C compiler identification is unknown"。
project(spriteAgent VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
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
# 主程序和测试放到 build/<前端>/<配置>/ 下同一个目录。
# 好处是 libssl / libcurl 这些运行时依赖只拷一份,两边的 exe 都能找到;
# 否则 tests/ 子目录里的测试 exe 会因为找不到 DLL 而起不来。
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# ========== 前端选择 ==========
# auto: 找得到 Qt6 就构建 GUI(Qt Creator 的套件会把 Qt6 加进 CMAKE_PREFIX_PATH),
#       找不到就构建 CLI(VSCode 的 CMakePresets 还会显式传 cli,不依赖这个探测)。
# 构建目录由 CMakePresets 决定:build/gui/... 和 build/cli/... 两套缓存互不相干。
set(SPRITEAGENT_FRONTEND "auto" CACHE STRING "构建哪个前端: auto / cli / gui")
set_property(CACHE SPRITEAGENT_FRONTEND PROPERTY STRINGS auto cli gui)

set(SPRITEAGENT_FRONTEND_RESOLVED "${SPRITEAGENT_FRONTEND}")
if(SPRITEAGENT_FRONTEND_RESOLVED STREQUAL "auto")
    find_package(Qt6 QUIET COMPONENTS Widgets)
    if(TARGET Qt6::Widgets)
        set(SPRITEAGENT_FRONTEND_RESOLVED "gui")
    else()
        set(SPRITEAGENT_FRONTEND_RESOLVED "cli")
    endif()
endif()

if(NOT SPRITEAGENT_FRONTEND_RESOLVED MATCHES "^(cli|gui)$")
    message(FATAL_ERROR
        "SPRITEAGENT_FRONTEND=${SPRITEAGENT_FRONTEND} 无效,只能是 auto / cli / gui")
endif()

if(SPRITEAGENT_FRONTEND_RESOLVED STREQUAL "gui")
    # third_party 里的 OpenSSL 是 MSVC 版(lib/VC/x64/MD),MinGW 链接不了。
    if(NOT MSVC)
        message(FATAL_ERROR
            "GUI 构建目前只支持 MSVC 工具链:third_party 的 OpenSSL 是 MSVC 版本。\n"
            "请在 Qt Creator 里选 MSVC2022 套件,或配置时指定 -DSPRITEAGENT_FRONTEND=cli。")
    endif()
    find_package(Qt6 REQUIRED COMPONENTS Widgets)
endif()

message(STATUS
    "spriteAgent frontend: ${SPRITEAGENT_FRONTEND_RESOLVED} "
    "(requested: ${SPRITEAGENT_FRONTEND})")

# ========== 选项 ==========
# GUI 默认不编测试:Qt Creator 里只有一个可运行目标,打开就能直接跑界面。
# CLI 保持原来的默认值;CMakePresets 里仍会逐项写清楚。
if(SPRITEAGENT_FRONTEND_RESOLVED STREQUAL "gui")
    option(BUILD_TESTS "Build tests" OFF)
    option(BUILD_EXAMPLES "Build examples" OFF)
else()
    option(BUILD_TESTS "Build tests" ON)
    option(BUILD_EXAMPLES "Build examples" ON)
endif()
option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)

# ========== 核心库 ==========
# main.cpp 之外的全部源文件编成一个静态库,让可执行文件和测试链接同一份实现。
# 显式列出文件,不用 source_group,不按模块拆 target —— Qt Creator 的目录树
# 就按磁盘上的 include/ 和 src/ 展示。
add_library(spriteAgent_core STATIC
    # ---------- 基础层 ----------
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
    src/index/file_index.cpp
    src/message/message.cpp
    src/db/history_db.cpp
    src/tools/tools.cpp
    src/tools/tool_registry.cpp
    src/tools/calculator.cpp
    src/tools/image_tool.cpp
    src/tools/index_tool.cpp
    src/tools/interaction_tool.cpp
    src/agent.cpp
    src/llm_client.cpp
    src/llm_config.cpp
    src/config/config.cpp
    # ---------- 适配层 ----------
    src/adapter/wire.cpp
    src/adapter/factory.cpp
    src/adapter/openai/codec.cpp
    src/adapter/openai/chat.cpp
    src/adapter/openai/image.cpp
    # ---------- MCP ----------
    src/mcp/transport_http.cpp
    src/mcp/mcp_types.cpp
    src/mcp/mcp_client.cpp
    src/mcp/mcp_registry.cpp
)

target_include_directories(spriteAgent_core PUBLIC
    ${CMAKE_SOURCE_DIR}/include
)
target_include_directories(spriteAgent_core PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

# ========== 第三方库 ==========
# 依赖挂在 spriteAgent_core 上(见 ThirdParty.cmake),链接它的目标自动继承。
# 必须在可执行目标之前:BUILD_TESTS 决定是否引入 googletest。
include(cmake/ThirdParty.cmake)

# ========== 可执行目标 ==========
# 两个前端共用同一个 target 名 spriteAgent,但二分之一的构建里只会创建其中一个。
# 这样 Qt Creator / VSCode 都只有一个可运行目标,不需要手动切换启动项。
if(SPRITEAGENT_FRONTEND_RESOLVED STREQUAL "gui")
    # Qt 的 Q_OBJECT 头文件交给 AUTOMOC;头文件也列进 sources,
    # 既让 moc 扫描,也让 Qt Creator 的项目树和磁盘结构一致。
    set(CMAKE_AUTOMOC ON)
    qt_add_executable(spriteAgent
        gui/src/backend.cpp
        gui/src/chat_view.cpp
        gui/src/choice_panel.cpp
        gui/src/common.cpp
        gui/src/context_panel.cpp
        gui/src/drawer.cpp
        gui/src/frameless_window.cpp
        gui/src/icons.cpp
        gui/src/input_bar.cpp
        gui/src/main.cpp
        gui/src/main_window.cpp
        gui/src/markdown.cpp
        gui/src/model_panel.cpp
        gui/src/session_sidebar.cpp
        gui/src/style.cpp

        gui/include/backend.hpp
        gui/include/chat_view.hpp
        gui/include/choice_panel.hpp
        gui/include/common.hpp
        gui/include/context_panel.hpp
        gui/include/drawer.hpp
        gui/include/frameless_window.hpp
        gui/include/icons.hpp
        gui/include/input_bar.hpp
        gui/include/main_window.hpp
        gui/include/markdown.hpp
        gui/include/model_panel.hpp
        gui/include/prompts.hpp
        gui/include/session_sidebar.hpp
        gui/include/style.hpp
        gui/include/style_tokens.hpp
    )

    set_target_properties(spriteAgent PROPERTIES
        WIN32_EXECUTABLE TRUE
        AUTOMOC ON
    )
    target_include_directories(spriteAgent PRIVATE
        ${CMAKE_SOURCE_DIR}/gui/include
    )
    target_link_libraries(spriteAgent PRIVATE
        spriteAgent_core
        Qt6::Widgets
        dwmapi
    )
    add_dependencies(spriteAgent spriteagent_runtime_dlls)
else()
    # ========== CLI 层 ==========
    # 进程边界上的东西都归这里:控制台 IO、斜杠命令。
    # 配置文件读取在 core 的 config 模块,两个前端共用。
    # 目录独立在 cli/,和 include/ src/ 平级,物理上把界面层和核心层隔开。
    # 依赖方向单向:cli -> core。
    add_library(spriteAgent_cli STATIC
        cli/src/command.cpp
    )

    target_include_directories(spriteAgent_cli PUBLIC
        ${CMAKE_SOURCE_DIR}/cli/include
    )
    target_link_libraries(spriteAgent_cli PUBLIC spriteAgent_core)

    add_executable(spriteAgent
        cli/src/main.cpp
    )
    target_link_libraries(spriteAgent PRIVATE spriteAgent_cli)
    add_dependencies(spriteAgent spriteagent_runtime_dlls)
endif()

# ========== 警告 ==========
include(cmake/CompilerWarnings.cmake)

# ========== Sanitizers ==========
include(cmake/Sanitizers.cmake)

target_compile_options(spriteAgent_core PRIVATE ${PROJECT_WARNINGS})
target_compile_options(spriteAgent PRIVATE ${PROJECT_WARNINGS})
if(SPRITEAGENT_FRONTEND_RESOLVED STREQUAL "cli")
    target_compile_options(spriteAgent_cli PRIVATE ${PROJECT_WARNINGS})
endif()

# ========== 测试 ==========
# enable_testing() 必须在顶层调,否则 build 根目录下不会生成 CTestTestfile.cmake,
# ctest 和 CMakePresets.json 里的 testPresets 都用不了。
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
