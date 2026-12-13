#include "ens/bit_field.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>

#include "ens/log.hpp"

namespace ens {

namespace {

// 与 C# 版一致：同一范围每 100 次才打一条告警
constexpr int kClampLogInterval = 100;

std::string FormatNumber(double v) {
    if (std::isnan(v)) return "NaN";
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%g", v);
    return buf;
}

}  // namespace

// ---------------- 静态状态 ----------------

uint8_t* BitField::buffer_ = nullptr;
int BitField::capacity_ = 0;
int BitField::startBitPos_ = 0;
int BitField::writeBitPos_ = 0;
int BitField::readBitPos_ = 0;
std::unordered_map<std::string, int> BitField::clampCounts_;

// ---------------- 缓冲绑定 ----------------

void BitField::SetBuffer(uint8_t* target, int capacity, int index) {
    buffer_ = target;
    capacity_ = target == nullptr ? 0 : capacity;
    startBitPos_ = index << 3;
    writeBitPos_ = startBitPos_;
    readBitPos_ = startBitPos_;
}

int BitField::BitLength() { return writeBitPos_ - startBitPos_; }
int BitField::ByteLength() { return (writeBitPos_ - startBitPos_ + 7) >> 3; }
int BitField::ReadBitLength() { return readBitPos_ - startBitPos_; }
int BitField::ReadByteLength() { return (readBitPos_ - startBitPos_ + 7) >> 3; }
int BitField::RemainingBits() {
    return buffer_ == nullptr ? 0 : (capacity_ << 3) - writeBitPos_;
}

int BitField::Flush() {
    const int bits = writeBitPos_ - startBitPos_;
    const int bytes = (bits + 7) >> 3;
    if (buffer_ != nullptr) {
        if (bits > 0 && (bits & 7) != 0) {
            buffer_[(writeBitPos_ - 1) >> 3] &= static_cast<uint8_t>((1 << (bits & 7)) - 1);
        }
        const int start = startBitPos_ >> 3;
        const int remaining = capacity_ - start - bytes;
        if (remaining <= 8) {
            LogError("[BitField] 缓冲即将写满：起点 " + std::to_string(start) + "，本次 " +
                     std::to_string(bytes) + " 字节，容量 " + std::to_string(capacity_) +
                     "，剩余 " + std::to_string(remaining));
        }
    }
    buffer_ = nullptr;
    capacity_ = 0;
    startBitPos_ = 0;
    writeBitPos_ = 0;
    readBitPos_ = 0;
    return bytes;
}

// ---------------- 写入 ----------------

void BitField::WriteI8(int8_t value, int8_t min, int8_t max) {
    const int8_t v = static_cast<int8_t>(ClampSigned(value, min, max, "WriteI8"));
    WriteBits(static_cast<uint64_t>(static_cast<int>(v) - static_cast<int>(min)),
              BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
}

void BitField::WriteU8(uint8_t value, uint8_t min, uint8_t max) {
    const uint8_t v = static_cast<uint8_t>(ClampSigned(value, min, max, "WriteU8"));
    WriteBits(static_cast<uint64_t>(static_cast<int>(v) - static_cast<int>(min)),
              BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
}

void BitField::WriteI16(int16_t value, int16_t min, int16_t max) {
    const int16_t v = static_cast<int16_t>(ClampSigned(value, min, max, "WriteI16"));
    WriteBits(static_cast<uint64_t>(static_cast<int>(v) - static_cast<int>(min)),
              BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
}

void BitField::WriteU16(uint16_t value, uint16_t min, uint16_t max) {
    const uint16_t v = static_cast<uint16_t>(ClampSigned(value, min, max, "WriteU16"));
    WriteBits(static_cast<uint64_t>(static_cast<int>(v) - static_cast<int>(min)),
              BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
}

// int32 差值按 32 位无符号回绕计算，与 C# unchecked 下 (ulong)(uint)(v - min) 的结果一致
void BitField::WriteI32(int32_t value, int32_t min, int32_t max) {
    const int32_t v = static_cast<int32_t>(ClampSigned(value, min, max, "WriteI32"));
    WriteBits(static_cast<uint64_t>(static_cast<uint32_t>(v) - static_cast<uint32_t>(min)),
              BitsFor(static_cast<uint64_t>(static_cast<uint32_t>(max) - static_cast<uint32_t>(min))));
}

void BitField::WriteU32(uint32_t value, uint32_t min, uint32_t max) {
    const uint32_t v = static_cast<uint32_t>(ClampUnsigned(value, min, max, "WriteU32"));
    WriteBits(static_cast<uint64_t>(v - min), BitsFor(static_cast<uint64_t>(max - min)));
}

void BitField::WriteI64(int64_t value, int64_t min, int64_t max) {
    const int64_t v = ClampSigned(value, min, max, "WriteI64");
    WriteBits(static_cast<uint64_t>(v) - static_cast<uint64_t>(min),
              BitsFor(static_cast<uint64_t>(max) - static_cast<uint64_t>(min)));
}

void BitField::WriteU64(uint64_t value, uint64_t min, uint64_t max) {
    const uint64_t v = ClampUnsigned(value, min, max, "WriteU64");
    WriteBits(v - min, BitsFor(max - min));
}

void BitField::WriteBool(bool value) { WriteBits(value ? 1ULL : 0ULL, 1); }

// 按 step 就近取整量化，读回 min+下标*step；截断会让量化值单向偏小，接收端表现成来回晃
void BitField::WriteFloat(float value, float min, float max, float step) {
    const float v = ClampFloat(value, min, max, step, "WriteFloat");
    // 与 C# 一致：float 相除后再转 double 取整，不是 double 相除
    const float ratio = (v - min) / step;
    const long long index = static_cast<long long>(std::round(static_cast<double>(ratio)));
    WriteBits(static_cast<uint64_t>(index), BitsFor(Steps(min, max, step)));
}

// ---------------- 读取 ----------------

int8_t BitField::ReadI8(int8_t min, int8_t max) {
    const uint64_t bits = ReadBits(BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
    return static_cast<int8_t>(static_cast<int>(min) + static_cast<int>(bits));
}

uint8_t BitField::ReadU8(uint8_t min, uint8_t max) {
    const uint64_t bits = ReadBits(BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
    return static_cast<uint8_t>(static_cast<int>(min) + static_cast<int>(bits));
}

int16_t BitField::ReadI16(int16_t min, int16_t max) {
    const uint64_t bits = ReadBits(BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
    return static_cast<int16_t>(static_cast<int>(min) + static_cast<int>(bits));
}

uint16_t BitField::ReadU16(uint16_t min, uint16_t max) {
    const uint64_t bits = ReadBits(BitsFor(static_cast<uint64_t>(static_cast<int>(max) - static_cast<int>(min))));
    return static_cast<uint16_t>(static_cast<int>(min) + static_cast<int>(bits));
}

// 与 C# 的 (int)((long)min + (long)bits) 等价：低 32 位相同
int32_t BitField::ReadI32(int32_t min, int32_t max) {
    const uint64_t bits =
        ReadBits(BitsFor(static_cast<uint64_t>(static_cast<uint32_t>(max) - static_cast<uint32_t>(min))));
    return static_cast<int32_t>(static_cast<uint32_t>(min) + static_cast<uint32_t>(bits));
}

uint32_t BitField::ReadU32(uint32_t min, uint32_t max) {
    const uint64_t bits = ReadBits(BitsFor(static_cast<uint64_t>(max - min)));
    return min + static_cast<uint32_t>(bits);
}

int64_t BitField::ReadI64(int64_t min, int64_t max) {
    const uint64_t bits = ReadBits(BitsFor(static_cast<uint64_t>(max) - static_cast<uint64_t>(min)));
    return static_cast<int64_t>(static_cast<uint64_t>(min) + bits);
}

uint64_t BitField::ReadU64(uint64_t min, uint64_t max) {
    const uint64_t bits = ReadBits(BitsFor(max - min));
    return min + bits;
}

bool BitField::ReadBool() { return ReadBits(1) != 0; }

float BitField::ReadFloat(float min, float max, float step) {
    const uint64_t bits = ReadBits(BitsFor(Steps(min, max, step)));
    return min + static_cast<float>(static_cast<int32_t>(bits)) * step;
}

// ---------------- 位读写核心 ----------------

void BitField::WriteBits(uint64_t value, int bits) {
    if (bits == 0) return;
    if (buffer_ == nullptr) throw ProtocolError("BitField.WriteBits 未绑定缓冲：请先调用 SetBuffer");

    const int lastByte = (writeBitPos_ + bits - 1) >> 3;
    if (lastByte >= capacity_) throw ProtocolError("BitField.WriteBits 写入越界：缓冲容量不足");

    int byteIndex = writeBitPos_ >> 3;
    int bitOffset = writeBitPos_ & 7;
    int remaining = bits;

    if (bitOffset + bits <= 8) {
        const uint32_t single = (1u << bits) - 1;
        buffer_[byteIndex] = static_cast<uint8_t>(
            (buffer_[byteIndex] & ~(single << bitOffset)) |
            ((static_cast<uint32_t>(value) & single) << bitOffset));
        writeBitPos_ += bits;
        return;
    }

    do {
        int take = 8 - bitOffset;
        if (take > remaining) take = remaining;
        const uint32_t mask = (1u << take) - 1;
        buffer_[byteIndex] = static_cast<uint8_t>(
            (buffer_[byteIndex] & ~(mask << bitOffset)) |
            ((static_cast<uint32_t>(value) & mask) << bitOffset));
        value >>= take;
        remaining -= take;
        byteIndex++;
        bitOffset = 0;
    } while (remaining > 0);

    writeBitPos_ += bits;
}

uint64_t BitField::ReadBits(int bits) {
    if (bits == 0) return 0;
    if (buffer_ == nullptr) throw ProtocolError("BitField.ReadBits 未绑定缓冲：请先调用 SetBuffer");

    const int lastByte = (readBitPos_ + bits - 1) >> 3;
    if (lastByte >= capacity_) throw ProtocolError("BitField.ReadBits 读取越界：剩余数据不足");

    int byteIndex = readBitPos_ >> 3;
    int bitOffset = readBitPos_ & 7;
    int remaining = bits;

    if (bitOffset + bits <= 8) {
        const uint32_t single = (1u << bits) - 1;
        const uint64_t value = static_cast<uint32_t>((buffer_[byteIndex] >> bitOffset) & single);
        readBitPos_ += bits;
        return value;
    }

    uint64_t result = 0;
    int shift = 0;
    do {
        int take = 8 - bitOffset;
        if (take > remaining) take = remaining;
        const uint32_t mask = (1u << take) - 1;
        result |= static_cast<uint64_t>((buffer_[byteIndex] >> bitOffset) & mask) << shift;
        shift += take;
        remaining -= take;
        byteIndex++;
        bitOffset = 0;
    } while (remaining > 0);

    readBitPos_ += bits;
    return result;
}

// ---------------- 辅助 ----------------

// 区间内 step 的份数，跨度不足一个 step 时返回 0
uint64_t BitField::Steps(float min, float max, float step) {
    const double span = (static_cast<double>(max) - static_cast<double>(min)) / static_cast<double>(step);
    return span >= 1.0 ? static_cast<uint64_t>(std::ceil(span)) : 0ULL;
}

// delta 需要的位数，delta 为 0 时返回 0
int BitField::BitsFor(uint64_t delta) {
    if (delta == 0) return 0;
    int bits = 1;
    if (delta >> 32 != 0) {
        bits += 32;
        delta >>= 32;
    }
    if (delta >> 16 != 0) {
        bits += 16;
        delta >>= 16;
    }
    if (delta >> 8 != 0) {
        bits += 8;
        delta >>= 8;
    }
    if (delta >> 4 != 0) {
        bits += 4;
        delta >>= 4;
    }
    if (delta >> 2 != 0) {
        bits += 2;
        delta >>= 2;
    }
    if (delta >> 1 != 0) {
        bits += 1;
    }
    return bits;
}

// min>max 属序列化器自身的写法错误，夹取无意义，仍抛异常；值越界一律夹取，不中断发包
int64_t BitField::ClampSigned(int64_t value, int64_t min, int64_t max, const char* name) {
    if (min > max) {
        throw ProtocolError(std::string("BitField.") + name + " 范围非法：min=" + std::to_string(min) +
                            " > max=" + std::to_string(max));
    }
    if (value >= min && value <= max) return value;
    const int64_t clamped = value < min ? min : max;
    LogClamped(name, static_cast<double>(min), static_cast<double>(max), static_cast<double>(value),
               static_cast<double>(clamped));
    return clamped;
}

uint64_t BitField::ClampUnsigned(uint64_t value, uint64_t min, uint64_t max, const char* name) {
    if (min > max) {
        throw ProtocolError(std::string("BitField.") + name + " 范围非法：min=" + std::to_string(min) +
                            " > max=" + std::to_string(max));
    }
    if (value >= min && value <= max) return value;
    const uint64_t clamped = value < min ? min : max;
    LogClamped(name, static_cast<double>(min), static_cast<double>(max), static_cast<double>(value),
               static_cast<double>(clamped));
    return clamped;
}

// NaN 无法比较大小，按区间下限处理
float BitField::ClampFloat(float value, float min, float max, float step, const char* name) {
    if (min > max) {
        throw ProtocolError(std::string("BitField.") + name + " 范围非法：min=" + FormatNumber(min) +
                            " > max=" + FormatNumber(max));
    }
    if (step <= 0.0f) {
        throw ProtocolError(std::string("BitField.") + name + " 步长必须为正：step=" + FormatNumber(step));
    }
    if (std::isnan(value)) {
        LogClamped(name, static_cast<double>(min), static_cast<double>(max),
                   std::numeric_limits<double>::quiet_NaN(), static_cast<double>(min));
        return min;
    }
    if (value >= min && value <= max) return value;
    const float clamped = value < min ? min : max;
    LogClamped(name, static_cast<double>(min), static_cast<double>(max), static_cast<double>(value),
               static_cast<double>(clamped));
    return clamped;
}

void BitField::LogClamped(const char* name, double min, double max, double value, double clamped) {
    const std::string key = std::string(name) + "|" + FormatNumber(min) + "|" + FormatNumber(max);
    const int count = ++clampCounts_[key];
    if (count != 1 && count % kClampLogInterval != 0) return;
    LogError(std::string("[BitField.") + name + "] 值 " + FormatNumber(value) + " 超出 [" +
             FormatNumber(min) + "," + FormatNumber(max) + "]，已夹取为 " + FormatNumber(clamped) +
             "（同范围累计第 " + std::to_string(count) + " 次）");
}

}  // namespace ens
