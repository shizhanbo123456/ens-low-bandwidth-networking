cmake_minimum_required(VERSION 3.16)
project(ens_netcode_cpp CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(ens_netcode STATIC
    src/buffer.cpp
    src/bit_field.cpp
    src/log.cpp
    src/time.cpp
    src/transport.cpp
    src/key_library.cpp
    src/rpc.cpp
    src/node.cpp
    src/room.cpp
    src/instance.cpp
    src/entry.cpp
    src/broadcast.cpp
)

target_include_directories(ens_netcode PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(WIN32)
    target_link_libraries(ens_netcode PUBLIC ws2_32 iphlpapi)
    target_compile_definitions(ens_netcode PUBLIC _WIN32_WINNT=0x0601)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(ens_netcode PUBLIC Threads::Threads)
endif()

# 核心库零引擎依赖；UE 侧单独引入 ue/ 适配层并定义 ENS_WITH_UE=1
if(ENS_WITH_UE)
    target_compile_definitions(ens_netcode PUBLIC ENS_WITH_UE=1)
endif()

# 开发期诊断：Debug 下默认检查帧内 3 连 0xFE 并告警（Release 自动关闭）
# 打开此开关后，命中帧直接拒绝发送，用于 CI / 自动化测试
option(ENS_STRICT_FRAME_CHECK "拒绝发送含 3 连 0xFE 的帧" OFF)
if(ENS_STRICT_FRAME_CHECK)
    target_compile_definitions(ens_netcode PUBLIC ENS_STRICT_FRAME_CHECK=1)
endif()
