// 位流读写：字节内从 bit0 起填，先写的占低位（LSB-first）
// 移植自 C# 版 Netcode/Common/utils/BitField.cs，线格式与取值语义逐位一致：
//   - 区间量化：值映射到 [min,max]，占用 ceil(log2(max-min+1)) 位；max==min 时占 0 位
//   - 浮点量化：按 step 就近取整（半值远离零），读回 min + 下标 * step
//   - 越界夹取：值超出 [min,max] 一律夹取并告警，不中断发包；min>max、step<=0 属调用方写法错误，抛 ProtocolError
//
// 全局状态：与 C# 版一样是进程级单例（一份 buffer + 3 个位游标），不可重入、不加锁。
// 同一时刻只允许一个序列化流程使用；多线程或多连接并发请由调用方串行化。
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "ens/buffer.hpp"  // ProtocolError

namespace ens {

class BitField {
public:
    // index 为字节下标，写读游标同时指到该字节开头
    // 相对 C# 多一个 capacity：C# 由 byte[].Length 隐式提供，C++ 需显式给出
    static void SetBuffer(uint8_t* target, int capacity, int index = 0);

    static int BitLength();        // 已写入位数
    static int ByteLength();       // 已写入字节数（向上取整）
    static int ReadBitLength();    // 已读取位数
    static int ReadByteLength();   // 已读取字节数（向上取整）
    static int RemainingBits();    // 缓冲剩余可写位数

    // 返回本次写入占用的字节数；末字节高位清零，随后解绑缓冲等外部下次提供
    static int Flush();

    // ---------------- 写入 ----------------
    static void WriteI8(int8_t value, int8_t min, int8_t max);
    static void WriteU8(uint8_t value, uint8_t min, uint8_t max);
    static void WriteI16(int16_t value, int16_t min, int16_t max);
    static void WriteU16(uint16_t value, uint16_t min, uint16_t max);
    static void WriteI32(int32_t value, int32_t min, int32_t max);
    static void WriteU32(uint32_t value, uint32_t min, uint32_t max);
    static void WriteI64(int64_t value, int64_t min, int64_t max);
    static void WriteU64(uint64_t value, uint64_t min, uint64_t max);
    static void WriteBool(bool value);
    static void WriteFloat(float value, float min, float max, float step);

    // ---------------- 读取 ----------------
    static int8_t ReadI8(int8_t min, int8_t max);
    static uint8_t ReadU8(uint8_t min, uint8_t max);
    static int16_t ReadI16(int16_t min, int16_t max);
    static uint16_t ReadU16(uint16_t min, uint16_t max);
    static int32_t ReadI32(int32_t min, int32_t max);
    static uint32_t ReadU32(uint32_t min, uint32_t max);
    static int64_t ReadI64(int64_t min, int64_t max);
    static uint64_t ReadU64(uint64_t min, uint64_t max);
    static bool ReadBool();
    static float ReadFloat(float min, float max, float step);

private:
    // 只有一个取值时占 0 位，写读都直接跳过
    static void WriteBits(uint64_t value, int bits);
    static uint64_t ReadBits(int bits);

    static uint64_t Steps(float min, float max, float step);  // 区间内 step 的份数，不足一份返回 0
    static int BitsFor(uint64_t delta);                       // delta 需要的位数，0 返回 0

    static int64_t ClampSigned(int64_t value, int64_t min, int64_t max, const char* name);
    static uint64_t ClampUnsigned(uint64_t value, uint64_t min, uint64_t max, const char* name);
    static float ClampFloat(float value, float min, float max, float step, const char* name);
    static void LogClamped(const char* name, double min, double max, double value, double clamped);

    static uint8_t* buffer_;
    static int capacity_;      // 缓冲字节数（C# 由 byte[].Length 提供）
    static int startBitPos_;
    static int writeBitPos_;
    static int readBitPos_;

    // 同一参数（名字 + 区间）的夹取计数，用于日志限流，避免高频包刷屏
    static std::unordered_map<std::string, int> clampCounts_;
};

}  // namespace ens
