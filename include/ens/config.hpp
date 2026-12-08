// ENS-Netcode C++ 版：全局配置与编译期开关
// 与 C# 端线格式逐字节兼容（大端序 / 0xFE 分隔符 / 1 字节长度）
#pragma once

#include <cstdint>

// ---- 引擎隔离 ----
// 核心库零引擎依赖。定义 ENS_WITH_UE 时启用 UE 适配层（include/ens/ue.hpp）
// 引擎专属代码一律用 #if ENS_WITH_UE 包住，保证本框架全部源码可直接进后端包
#ifndef ENS_WITH_UE
#define ENS_WITH_UE 0
#endif

// ---- 开发期诊断开关 ----
// 检查「帧内连续 >=3 个 0xFE」：这种帧会被接收端分帧器误判为边界而丢弃。
// 只做告警，不改变线格式；Release（NDEBUG）下整体编译掉，零开销。
#ifndef ENS_DEBUG_FRAME_CHECK
#ifdef NDEBUG
#define ENS_DEBUG_FRAME_CHECK 0
#else
#define ENS_DEBUG_FRAME_CHECK 1
#endif
#endif

// 打开后，命中 3 连分隔符的帧直接拒绝发送（CI / 自动化测试用，让隐患变硬失败）
#ifndef ENS_STRICT_FRAME_CHECK
#define ENS_STRICT_FRAME_CHECK 0
#endif

namespace ens {

// ---- 线格式常量（改动即破坏与 C# 的互通）----
constexpr uint8_t kSeparator = 0xFE;   // 帧分隔符
constexpr int kStartSeparatorLength = 5;
constexpr int kEndSeparatorLength = 3;
constexpr int kMaxFrameLength = 1400;  // 发送缓冲容量（可容纳多帧合批）
// 单帧长度字段上限：长度用 1 字节表示，且不得等于分隔符 0xFE(254)，故最大 253
constexpr int kMaxFrameBodyLength = 253;
constexpr int kRpcParamBufferSize = 256;  // C# 端 RpcWire.ParamBufferSize
constexpr int kMaxRpcParams = 6;          // C# 端生成 Action<T1..T6>
constexpr int kMaxStringBytes = 255;      // C# StringSerializer 1 字节长度头

// ---- 消息头（同一消息两个方向共用同一字节值）----
namespace header {
constexpr uint8_t C = 67;  // 分配 clientId
constexpr uint8_t D = 68;  // 断开
constexpr uint8_t E = 69;  // 房间成员事件
constexpr uint8_t F = 70;  // Rpc 调用
constexpr uint8_t H = 72;  // 心跳
constexpr uint8_t M = 77;  // 房间管理器事件
constexpr uint8_t N = 78;  // 房间事件
constexpr uint8_t R = 82;  // 房间增删
}  // namespace header

}  // namespace ens
