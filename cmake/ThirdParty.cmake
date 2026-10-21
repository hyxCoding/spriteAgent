set(THIRD_PARTY_DIR "${CMAKE_SOURCE_DIR}/third_party")

target_include_directories(spriteAgent PRIVATE
    "${THIRD_PARTY_DIR}/stb"
    "${THIRD_PARTY_DIR}/nlohmann_json"
    "${THIRD_PARTY_DIR}/cpp-httplib-0.61.0"
)

target_compile_definitions(spriteAgent PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)

if(WIN32)
    set(ONNXRUNTIME_ROOT "${THIRD_PARTY_DIR}/onnxruntime-win-x64-1.19.0")
    set(OPENSSL_ROOT "${THIRD_PARTY_DIR}/openssl-win64-v3.5.8")

    target_include_directories(spriteAgent PRIVATE
        "${ONNXRUNTIME_ROOT}/include"
        "${OPENSSL_ROOT}/include"
    )
    target_link_directories(spriteAgent PRIVATE
        "${ONNXRUNTIME_ROOT}/lib"
        "${OPENSSL_ROOT}/lib/VC/x64/MD"
    )
    target_link_libraries(spriteAgent PRIVATE
        onnxruntime
        libssl
        libcrypto
        ws2_32
        crypt32
    )

    add_custom_command(TARGET spriteAgent POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll"
            "${OPENSSL_ROOT}/bin/libssl-3-x64.dll"
            "${OPENSSL_ROOT}/bin/libcrypto-3-x64.dll"
            $<TARGET_FILE_DIR:spriteAgent>
        COMMENT "Copying runtime DLLs"
    )
elseif(UNIX)
    set(ONNXRUNTIME_ROOT "${THIRD_PARTY_DIR}/onnxruntime-linux-x64-1.19.0")
    set(OPENSSL_ROOT "${THIRD_PARTY_DIR}/openssl-linux-x64")
    set(OPENSSL_LIB_DIR "${OPENSSL_ROOT}/lib64")
    find_file(SPRITEAGENT_CA_CERT_FILE
        NAMES ca-certificates.crt ca-bundle.crt
        PATHS /etc/ssl/certs /etc/pki/tls/certs
    )
    if(NOT SPRITEAGENT_CA_CERT_FILE)
        message(FATAL_ERROR "Could not find a system CA certificate bundle")
    endif()

    target_include_directories(spriteAgent PRIVATE
        "${ONNXRUNTIME_ROOT}/include"
        "${OPENSSL_ROOT}/include"
    )
    target_compile_definitions(spriteAgent PRIVATE
        SPRITEAGENT_CA_CERT_FILE="${SPRITEAGENT_CA_CERT_FILE}"
    )
    target_link_directories(spriteAgent PRIVATE
        "${ONNXRUNTIME_ROOT}/lib"
        "${OPENSSL_LIB_DIR}"
    )
    target_link_libraries(spriteAgent PRIVATE
        onnxruntime
        ssl
        crypto
        ${CMAKE_DL_LIBS}
    )
    set_property(TARGET spriteAgent APPEND PROPERTY BUILD_RPATH
        "${ONNXRUNTIME_ROOT}/lib;${OPENSSL_LIB_DIR}"
    )
else()
    message(FATAL_ERROR "Unsupported platform for third-party dependencies")
endif()
