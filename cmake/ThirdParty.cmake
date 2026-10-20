# ============================================================
# ThirdParty.cmake
# 第三方库统一入口
# 项目里按需启用
# ============================================================

# ========== 第三方库根目录 ==========
set(THIRD_PARTY_DIR "D:/third_party")

target_include_directories(spriteAgent PRIVATE
    ${THIRD_PARTY_DIR}/stb
)

target_include_directories(spriteAgent PRIVATE
    ${THIRD_PARTY_DIR}/nlohmann_json
)

target_include_directories(spriteAgent PRIVATE
    ${THIRD_PARTY_DIR}/onnxruntime-win-x64-1.19.0/include
)

target_link_directories(spriteAgent PRIVATE
    ${THIRD_PARTY_DIR}/onnxruntime-win-x64-1.19.0/lib
)
target_link_libraries(spriteAgent PRIVATE onnxruntime)

add_custom_command(TARGET spriteAgent POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${THIRD_PARTY_DIR}/onnxruntime-win-x64-1.19.0/lib/onnxruntime.dll
        $<TARGET_FILE_DIR:spriteAgent>
    COMMENT "Copying DLLs"
)

set(OPENSSL_ROOT     "D:/third_party/openssl-win64-v3.5.8")
set(OPENSSL_INCLUDE  "${OPENSSL_ROOT}/include")
set(OPENSSL_LIB_DIR  "${OPENSSL_ROOT}/lib/VC/x64/MD")
set(OPENSSL_BIN_DIR  "${OPENSSL_ROOT}/bin")


target_include_directories(spriteAgent PRIVATE
    ${OPENSSL_INCLUDE}
)


target_include_directories(spriteAgent PRIVATE
    "${THIRD_PARTY_DIR}/cpp-httplib-0.61.0"
)
# 开启 HTTPS
target_compile_definitions(spriteAgent PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)

# 库搜索目录 + 链接库
target_link_directories(spriteAgent PRIVATE ${OPENSSL_LIB_DIR})
target_link_libraries(spriteAgent PRIVATE
    libssl
    libcrypto
    ws2_32
    crypt32
)

# 构建后把 DLL 拷到 exe 同目录，运行时不用手动拷
add_custom_command(TARGET spriteAgent POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${OPENSSL_BIN_DIR}/libssl-3-x64.dll"
        "${OPENSSL_BIN_DIR}/libcrypto-3-x64.dll"
        $<TARGET_FILE_DIR:spriteAgent>
)