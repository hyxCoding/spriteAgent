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

# ========== 依赖路径 ==========
# 每个库单独配置,可指向不同目录;换机器只改这里,也可用 -D<变量名>=... 覆盖
set(STB_DIR           "D:/third_party/stb"                  CACHE PATH "stb 目录")
set(NLOHMANN_JSON_DIR "D:/third_party/nlohmann_json"        CACHE PATH "nlohmann_json 目录")
set(OPENSSL_DIR       "D:/third_party/openssl-win64-v3.5.8" CACHE PATH "OpenSSL 根目录")
set(CURL_DIR          "D:/third_party/curl-8.23.0"          CACHE PATH "curl 源码目录")
set(SQLITECPP_DIR     "D:/third_party/SQLiteCpp-3.4.0"      CACHE PATH "SQLiteCpp 源码目录")
set(GOOGLETEST_DIR    "D:/third_party/googletest-1.18.0"    CACHE PATH "googletest 源码目录")

# 变量名故意不叫 OPENSSL_ROOT:CMake 3.27+ 的 CMP0144 把 <PACKAGENAME>_ROOT
# 当成 find_package 的搜索根,叫 OPENSSL_ROOT 会被 curl 里的 find_package(OpenSSL)
# 看到并报 "OPENSSL_ROOT is set ... find_package is ignoring the variable"。
# OPENSSL_ROOT_DIR(带 _DIR)才是 FindOpenSSL 认的变量,下面会显式设置。

# ========== 依赖存在性检查 ==========
# 这里列的是"后面真的会用到"的文件:头文件、导入库、运行时 DLL。
# 少一个就停,不做任何降级处理。
set(_spriteagent_required
    "${STB_DIR}/stb_image.h"
    "${STB_DIR}/stb_image_write.h"
    "${NLOHMANN_JSON_DIR}/json.hpp"

    # curl 是源码包,从源码编(见下面 curl 段),所以要检查头文件和 CMakeLists
    "${CURL_DIR}/include/curl/curl.h"
    "${CURL_DIR}/CMakeLists.txt"

    "${OPENSSL_DIR}/include/openssl/ssl.h"
    "${OPENSSL_DIR}/lib/VC/x64/MD/libssl.lib"
    "${OPENSSL_DIR}/lib/VC/x64/MD/libcrypto.lib"
    "${OPENSSL_DIR}/bin/libssl-3-x64.dll"
    "${OPENSSL_DIR}/bin/libcrypto-3-x64.dll"
)

foreach(_file IN LISTS _spriteagent_required)
    if(NOT EXISTS "${_file}")
        message(FATAL_ERROR
            "找不到依赖文件: ${_file}\n"
            "检查 cmake/ThirdParty.cmake 开头的各依赖路径")
    endif()
endforeach()

# ---------- stb / nlohmann_json ----------
# stb 要给测试用(测试里 include <stb_image.h> 读回像素),所以不能是 PRIVATE
target_include_directories(spriteAgent_core PUBLIC
    ${STB_DIR}
    ${NLOHMANN_JSON_DIR}
)

# ---------- OpenSSL ----------
# 这个包只带 MD(Release CRT)版,没有 MDd 目录。导入库本身不含 CRT 代码,
# 链接不会报错;但 Debug 构建的 exe 用 /MDd,和 DLL 内部的 /MD 是两套 CRT,
# 跨边界传 FILE* / malloc 内存时才会出问题
set(OPENSSL_INCLUDE  "${OPENSSL_DIR}/include")
set(OPENSSL_LIB_DIR  "${OPENSSL_DIR}/lib/VC/x64/MD")
set(OPENSSL_BIN_DIR  "${OPENSSL_DIR}/bin")

target_include_directories(spriteAgent_core PUBLIC
    ${OPENSSL_INCLUDE}
)

target_link_directories(spriteAgent_core PUBLIC ${OPENSSL_LIB_DIR})
target_link_libraries(spriteAgent_core PUBLIC
    libssl
    libcrypto
    ws2_32
    crypt32
)

# ---------- curl ----------
# curl-8.23.0 是**源码包**(目录里只有 configure / CMakeLists.txt,没有预编译产物),
# 所以和 googletest 一样用 add_subdirectory 从源码编,单独给一个 binary dir,
# 不污染 build 根目录。
#
# 选共享库而不是静态库:静态 libcurl 的依赖是
#   target_link_libraries(libcurl_static PRIVATE ${CURL_LIBS})
# 是 PRIVATE,Windows 那批系统库(ws2_32 / wldap32 / normaliz / bcrypt 等)
# 不会传递给链接者,缺哪个符号只能在链接 exe 时才炸。共享库把这些全封在
# libcurl.dll 里,我们只要链导入库 + 拷 DLL。
# 跨 DLL 边界只传 char*,不传 CRT 对象,所以 /MD 的 curl.dll 和 /MDd 的
# Debug exe 混用没问题(和 OpenSSL 那几个 DLL 的情形相同)。
#
# find_package(OpenSSL REQUIRED) 是 curl 自己调的,它通过 imported target
# OpenSSL::SSL / OpenSSL::Crypto 链接。我们这份 OpenSSL 是 vcpkg 布局
# (lib/VC/x64/MD),FindOpenSSL 的自动探测在 MSVC 下对 runtime 后缀
# (MD/MDd)有玄学,所以把三个 cache 变量直接钉死,让 find_path/find_library
# 跳过搜索 —— 这是 CMake 的既定行为:变量已在 cache 里就不再找。
set(OPENSSL_ROOT_DIR "${OPENSSL_DIR}")
set(OPENSSL_INCLUDE_DIR "${OPENSSL_INCLUDE}" CACHE PATH "" FORCE)
set(OPENSSL_SSL_LIBRARY "${OPENSSL_LIB_DIR}/libssl.lib" CACHE FILEPATH "" FORCE)
set(OPENSSL_CRYPTO_LIBRARY "${OPENSSL_LIB_DIR}/libcrypto.lib" CACHE FILEPATH "" FORCE)

# 只编 libcurl:不编 curl.exe、不要静态库、不跑测试和示例。
# PICKY_COMPILER 关掉,别拿本项目的严格警告级别去要求 curl 自己的代码。
set(BUILD_CURL_EXE        OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS     ON  CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS     OFF CACHE BOOL "" FORCE)
set(CURL_USE_OPENSSL      ON  CACHE BOOL "" FORCE)
set(CURL_USE_PKGCONFIG    OFF CACHE BOOL "" FORCE)
set(CURL_LTO              OFF CACHE BOOL "" FORCE)
set(PICKY_COMPILER        OFF CACHE BOOL "" FORCE)
set(CURL_BUILD_EVERYTHING OFF CACHE BOOL "" FORCE)

# libpsl 是「公共后缀列表」,curl 拿它校验 cookie 的域名边界。
# curl 里是 option(CURL_USE_LIBPSL ON) + find_package(Libpsl MODULE REQUIRED),
# 本机没有这个库,不关掉就是 configure 阶段直接 FATAL_ERROR。
# 本项目只发一次 POST、不碰 cookie,关掉没有任何影响。
set(CURL_USE_LIBPSL       OFF CACHE BOOL "" FORCE)

# 关掉 curl 自己的测试。不只是省时间 —— 不关的话 CI 的 cppcheck 会直接挂。
# curl 的 tests/ 下有 4 个 unity bundle 目标(perf / libtests / units / servers),
# 每个都只有**一个**源文件,而且是 add_custom_command 用 perl 在构建期才生成的:
#   add_custom_command(OUTPUT "${BUNDLE}.c" COMMAND perl mk-unity.pl ...)
#   add_executable(${BUNDLE} EXCLUDE_FROM_ALL "${BUNDLE}.c")
# 相对路径的 "${BUNDLE}.c" 会被 CMake 算成二进制目录下的生成文件,于是
# compile_commands.json 里出现 build/lint/_deps/curl/tests/perf/perf.c 这种
# 「构建完才有」的条目。而 lint job 只 configure 不 build,cppcheck 加载项目时
# 会逐条 isFile() 校验,缺一个就整体退出(does not exist / failed to load project)。
# 注意 -i build 救不了:-i 是加载**之后**才过滤文件,-i 到不了那一步。
#
# BUILD_TESTING 是 CTest 的约定变量,但本项目不读它(测试开关是自己顶层的
# BUILD_TESTS + 显式 enable_testing()),googletest 也是无条件 enable_testing(),
# 所以这里只作用于 curl。curl 侧入口:CMakeLists.txt 的 option(BUILD_TESTING ON)
# -> CURL_BUILD_TESTING -> if(CURL_BUILD_TESTING) add_subdirectory(tests)。
set(BUILD_TESTING         OFF CACHE BOOL "" FORCE)

add_subdirectory("${CURL_DIR}"
                 "${CMAKE_BINARY_DIR}/_deps/curl"
                 EXCLUDE_FROM_ALL)

# BUILD_SHARED_LIBS 是全局开关,会一直影响后面所有不带类型的 add_library。
# 上面为了 curl 打开它,这里必须收回去:下面还要 add_subdirectory(googletest),
# gtest 的 cxx_library 用的就是 add_library(gtest <源文件>) —— 不收回的话
# gtest / gtest_main 会被编成 DLL,而 gtest 把产物目录写死成
# ${CMAKE_BINARY_DIR}/bin,和 exe 所在的 ${CMAKE_RUNTIME_OUTPUT_DIRECTORY} 不是同一层,
# 运行时找不到 gtest_main.dll 直接 0xc0000135。curl 的目标已经建好了,改回去不影响它。
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

# ========== SQLiteCpp ==========
# 包内自带 sqlite3.c(SQLITECPP_INTERNAL_SQLITE 默认 ON),从源码编,
# 不联网、也不去找系统里的 sqlite3。
#
# 必须放在上面 BUILD_SHARED_LIBS 收回 OFF 之后:SQLiteCpp 和 sqlite3 都是
# 不带类型的 add_library,开关是 ON 的话会被编成 DLL —— 和 googletest 当初
# 踩的是同一个坑(产物落在别的目录,运行时 0xc0000135)。
foreach(_file IN ITEMS
    "${SQLITECPP_DIR}/CMakeLists.txt"
    "${SQLITECPP_DIR}/sqlite3/sqlite3.c"
)
    if(NOT EXISTS "${_file}")
        message(FATAL_ERROR
            "找不到依赖文件: ${_file}\n"
            "当前 SQLITECPP_DIR = \"${SQLITECPP_DIR}\"")
    endif()
endforeach()

# 默认全是开的:会去 find_package(Python) 找 cpplint、找 cppcheck、
# 装 install 规则,在 configure 阶段引入和本项目无关的失败
set(SQLITECPP_RUN_CPPLINT     OFF CACHE BOOL "" FORCE)
set(SQLITECPP_RUN_CPPCHECK    OFF CACHE BOOL "" FORCE)
set(SQLITECPP_BUILD_EXAMPLES  OFF CACHE BOOL "" FORCE)
set(SQLITECPP_BUILD_TESTS     OFF CACHE BOOL "" FORCE)
set(SQLITECPP_INSTALL         OFF CACHE BOOL "" FORCE)
set(SQLITECPP_INCLUDE_SCRIPT  OFF CACHE BOOL "" FORCE)
set(SQLITECPP_INTERNAL_SQLITE ON  CACHE BOOL "" FORCE)

add_subdirectory("${SQLITECPP_DIR}"
                 "${CMAKE_BINARY_DIR}/_deps/SQLiteCpp"
                 EXCLUDE_FROM_ALL)

# PRIVATE:只有 history_db.cpp 用到,SQLiteCpp 的头文件不往外传
target_link_libraries(spriteAgent_core PRIVATE SQLiteCpp)

# 它的头文件不是本项目的代码,按 SYSTEM 引入:否则 -Wconversion /
# -Wold-style-cast 这类严格警告会烧到第三方头上
target_include_directories(spriteAgent_core SYSTEM PRIVATE "${SQLITECPP_DIR}/include")

# libcurl_shared 自带 INTERFACE_INCLUDE_DIRECTORIES 指向 curl 的 include 目录,
# 所以 <curl/curl.h> 不用再手写 include 路径。
# PRIVATE:只有 llm_client.cpp 用到,不需要传播给可执行文件和测试。
target_link_libraries(spriteAgent_core PRIVATE libcurl_shared)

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
        "${OPENSSL_BIN_DIR}/libssl-3-x64.dll"
        "${OPENSSL_BIN_DIR}/libcrypto-3-x64.dll"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    # libcurl.dll 是本项目自己编出来的,用生成器表达式取实际产物路径
    # (Windows 上文件名/后缀由 curl 的 CMake 决定,Debug 还会带 -d 后缀,不手写)。
    # 正常情况下 curl 不自定义输出目录,会继承上面的 CMAKE_RUNTIME_OUTPUT_DIRECTORY,
    # 也就是 DLL 已经直接落在 exe 旁边;这行是幂等兜底(copy_if_different 遇到
    # 源和目标相同会跳过),防止哪天 curl 改了输出规则导致运行时找不到 DLL。
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:libcurl_shared>"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    COMMENT "Copying runtime DLLs"
    VERBATIM
)

# libcurl.dll 要先编出来才能拷。上面 COMMAND 里的 $<TARGET_FILE:...> 只是
# 展开路径,add_custom_target 不会因此自动建立构建依赖,必须显式写一行,
# 否则并行构建时 copy 可能跑在 curl 编译完成之前,拷到空文件或直接失败。
add_dependencies(spriteagent_runtime_dlls libcurl_shared)

# ========== googletest ==========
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
