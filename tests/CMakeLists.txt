# ============================================================
# tests/CMakeLists.txt
# 单元测试。只覆盖后端模块,不打网络、不跑模型推理。
# ============================================================

add_executable(test_core
    test_core.cpp
)

# spriteAgent_core 的 include / 链接库都是 PUBLIC,链接它就能拿到
# stb、nlohmann_json、openssl 等全部依赖。
# 刻意不链 spriteAgent_cli:cli 只是调用方(进程边界),主体是 include/ + src/,
# 那一层不写测试,测试也就不该拿到它的头文件搜索路径
target_link_libraries(test_core PRIVATE
    spriteAgent_core
    GTest::gtest_main
)

# 测试代码也按项目的警告级别编,别让测试里悄悄攒警告
target_compile_options(test_core PRIVATE ${PROJECT_WARNINGS})

# 输出目录不在这里设:顶层的 CMAKE_RUNTIME_OUTPUT_DIRECTORY 会被子目录继承,
# test_core 和 spriteAgent.exe 自动落在同一层,运行时 DLL 只拷一份两边都能找到

# 和主程序一样,依赖同一个 DLL 拷贝目标(libcurl / libssl / libcrypto)
add_dependencies(test_core spriteagent_runtime_dlls)

include(GoogleTest)

# PRE_TEST:枚举用例推迟到 ctest 运行时,那时 DLL 一定已经在位了。
# 默认的 POST_BUILD 模式会在编译完立刻执行 test_core --gtest_list_tests,
# 全新构建且还没拷 DLL 时会直接失败
gtest_discover_tests(test_core DISCOVERY_MODE PRE_TEST)
