cmake_minimum_required(VERSION 3.10)
project(ws_client C)

set(CMAKE_C_STANDARD 99)

# 头文件路径
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/core-net
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/plat/unix
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/event-libs
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/event-libs/poll
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/tls
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/system
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/system/async-dns
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/roles
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/roles/http
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/roles/h1
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/roles/ws
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/roles/mbedtls
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/tls/mbedtls/wrapper/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/tls/mbedtls/wrapper/include/internal
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/tls/mbedtls/wrapper/include/openssl
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/tls/mbedtls/wrapper/include/platform
    ${CMAKE_CURRENT_SOURCE_DIR}/external/mbedtls/include
)

# 库文件路径
link_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/external/mbedtls/lib
)

# 收集libwebosockets的源代码文件
file(GLOB_RECURSE LWS_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/libwebosockets/src/*.c
)

# 静态库
add_library(websockets STATIC ${LWS_SOURCES})

# 链接库
target_link_libraries(websockets
    mbedtls
    mbedx509
    mbedcrypto
    pthread
    m
)

# 可执行文件
add_executable(ws_client ws_client.c)

# 链接库
target_link_libraries(ws_client
    websockets
    mbedtls
    mbedx509
    mbedcrypto
    pthread
    m
)