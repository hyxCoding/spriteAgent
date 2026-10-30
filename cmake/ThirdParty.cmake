# ============================================================
# ThirdParty.cmake
# 第三方库统一入口
#
# 依赖全部挂在 spriteAgent_core 上并且是 PUBLIC:
# 可执行文件和测试都链接这个静态库,两边自动拿到同一套 include 路径和链接库,
# 不需要在每个目标上再写一遍。
#
# 路径写死,不做 find_package 之类的自动查找。缺了就在 configure 阶段报出
# 具体是哪个文件,不留到编译期变成一堆 "无法打开源文件 json.hpp"。
# ============================================================

# ========== 第三方库根目录 ==========
# 换机器时用 -DTHIRD_PARTY_DIR=... 覆盖即可
set(THIRD_PARTY_DIR "D:/third_party" CACHE PATH "第三方库根目录")

set(ONNXRUNTIME_ROOT "${THIRD_PARTY_DIR}/onnxruntime-win-x64-1.19.0")
set(OPENSSL_ROOT     "${THIRD_PARTY_DIR}/openssl-win64-v3.5.8")

# ========== 依赖存在性检查 ==========
# 这里列的是"后面真的会用到"的文件:头文件、导入库、运行时 DLL。
# 少一个就停,不做任何降级处理。
set(_spriteagent_required
    "${THIRD_PARTY_DIR}/stb/stb_image.h"
    "${THIRD_PARTY_DIR}/stb/stb_image_write.h"
    "${THIRD_PARTY_DIR}/nlohmann_json/json.hpp"
    "${THIRD_PARTY_DIR}/cpp-httplib-0.61.0/httplib.h"

    "${ONNXRUNTIME_ROOT}/include/onnxruntime_cxx_api.h"
    "${ONNXRUNTIME_ROOT}/lib/onnxruntime.lib"
    "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll"

    "${OPENSSL_ROOT}/include/openssl/ssl.h"
    "${OPENSSL_ROOT}/lib/VC/x64/MD/libssl.lib"
    "${OPENSSL_ROOT}/lib/VC/x64/MD/libcrypto.lib"
    "${OPENSSL_ROOT}/bin/libssl-3-x64.dll"
    "${OPENSSL_ROOT}/bin/libcrypto-3-x64.dll"
)

foreach(_file IN LISTS _spriteagent_required)
    if(NOT EXISTS "${_file}")
        message(FATAL_ERROR
            "找不到依赖文件: ${_file}\n"
            "当前 THIRD_PARTY_DIR = \"${THIRD_PARTY_DIR}\"")
    endif()
endforeach()

# ---------- stb / nlohmann_json / onnxruntime ----------
# stb 要给测试用(测试里 include <stb_image.h> 读回像素),所以不能是 PRIVATE
target_include_directories(spriteAgent_core PUBLIC
    ${THIRD_PARTY_DIR}/stb
    ${THIRD_PARTY_DIR}/nlohmann_json
    ${ONNXRUNTIME_ROOT}/include
)

target_link_directories(spriteAgent_core PUBLIC
    ${ONNXRUNTIME_ROOT}/lib
)
target_link_libraries(spriteAgent_core PUBLIC onnxruntime)

# ---------- OpenSSL ----------
# 这个包只带 MD(Release CRT)版,没有 MDd 目录。导入库本身不含 CRT 代码,
# 链接不会报错;但 Debug 构建的 exe 用 /MDd,和 DLL 内部的 /MD 是两套 CRT,
# 跨边界传 FILE* / malloc 内存时才会出问题
set(OPENSSL_INCLUDE  "${OPENSSL_ROOT}/include")
set(OPENSSL_LIB_DIR  "${OPENSSL_ROOT}/lib/VC/x64/MD")
set(OPENSSL_BIN_DIR  "${OPENSSL_ROOT}/bin")

target_include_directories(spriteAgent_core PUBLIC
    ${OPENSSL_INCLUDE}
    "${THIRD_PARTY_DIR}/cpp-httplib-0.61.0"
)

# 开启 HTTPS。只有 llm_client.cpp 用到,不需要传播给链接者
target_compile_definitions(spriteAgent_core PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)

target_link_directories(spriteAgent_core PUBLIC ${OPENSSL_LIB_DIR})
target_link_libraries(spriteAgent_core PUBLIC
    libssl
    libcrypto
    ws2_32
    crypt32
)

# ========== 运行时 DLL ==========
# 用一个独立目标统一拷 DLL,主程序和测试都依赖它。
# 不用 add_custom_command(TARGET ...) 的原因有两个:
#   1) 它不能跨目录,主程序在顶层、测试在 tests/ 下,得写两份
#   2) 两个目标的 POST_BUILD 并行执行时会同时往同一目录写同名 DLL,可能撞车
add_custom_target(spriteagent_runtime_dlls
    # 这个目标可能比 exe 先跑,输出目录还不一定存在
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${OPENSSL_BIN_DIR}/libssl-3-x64.dll"
        "${OPENSSL_BIN_DIR}/libcrypto-3-x64.dll"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    COMMENT "Copying runtime DLLs"
    VERBATIM
)

# ========== googletest ==========
set(GOOGLETEST_DIR "D:/third_party/googletest-1.18.0" CACHE PATH "googletest 源码根目录")

if(BUILD_TESTS)
    if(NOT EXISTS "${GOOGLETEST_DIR}/CMakeLists.txt")
        message(FATAL_ERROR
            "BUILD_TESTS=ON,但 GOOGLETEST_DIR 没指向 googletest 源码目录。\n"
            "当前值: \"${GOOGLETEST_DIR}\"\n"
            "传参: cmake --preset debug -DGOOGLETEST_DIR=<googletest 源码根目录>")
    endif()

    # 不装进系统、不编 gmock:测试只用 gtest,少一半构建时间
    set(INSTALL_GTEST OFF)
    set(BUILD_GMOCK OFF)

    # 单独给一个 binary dir,不污染 build 根目录
    add_subdirectory("${GOOGLETEST_DIR}"
                     "${CMAKE_BINARY_DIR}/_deps/googletest"
                     EXCLUDE_FROM_ALL)
endif()
