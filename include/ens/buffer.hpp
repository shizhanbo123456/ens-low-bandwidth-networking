// 字节读写与缓冲池
// 关键：所有多字节整数一律大端序（网络序），与 C# 各 XxxSerializer 逐字节一致
#pragma once

#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace ens {

class ProtocolError : public std::runtime_error {
public:
    explicit ProtocolError(const std::string& what) : std::runtime_error(what) {}
};

// 对应 C# Segment：一帧内某段字节的区间
struct Segment {
    int start = 0;
    int length = 0;
    Segment() = default;
    Segment(int s, int l) : start(s), length(l) {}
};

using Bytes = std::vector<uint8_t>;

// ---------------- 写入 ----------------
class ByteWriter {
public:
    ByteWriter(uint8_t* buffer, int capacity, int index = 0)
        : buf_(buffer), cap_(capacity), idx_(index) {}

    int index() const { return idx_; }
    void set_index(int i) { idx_ = i; }
    int capacity() const { return cap_; }
    int remaining() const { return cap_ - idx_; }
    uint8_t* data() { return buf_; }
    const uint8_t* data() const { return buf_; }

    bool CanWrite(int n) const { return cap_ - idx_ >= n; }

    void PutU8(uint8_t v) {
        Require(1);
        buf_[idx_++] = v;
    }
    void PutI8(int8_t v) { PutU8(static_cast<uint8_t>(v)); }
    void PutBool(bool v) { PutU8(v ? 1 : 0); }

    void PutU16(uint16_t v) {
        Require(2);
        buf_[idx_] = static_cast<uint8_t>(v >> 8);
        buf_[idx_ + 1] = static_cast<uint8_t>(v);
        idx_ += 2;
    }
    void PutI16(int16_t v) { PutU16(static_cast<uint16_t>(v)); }

    void PutU32(uint32_t v) {
        Require(4);
        buf_[idx_] = static_cast<uint8_t>(v >> 24);
        buf_[idx_ + 1] = static_cast<uint8_t>(v >> 16);
        buf_[idx_ + 2] = static_cast<uint8_t>(v >> 8);
        buf_[idx_ + 3] = static_cast<uint8_t>(v);
        idx_ += 4;
    }
    void PutI32(int32_t v) { PutU32(static_cast<uint32_t>(v)); }

    void PutU64(uint64_t v) {
        Require(8);
        for (int i = 0; i < 8; ++i) buf_[idx_ + i] = static_cast<uint8_t>(v >> (56 - 8 * i));
        idx_ += 8;
    }
    void PutI64(int64_t v) { PutU64(static_cast<uint64_t>(v)); }

    void PutF32(float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        PutU32(bits);
    }
    void PutF64(double v) {
        uint64_t bits;
        std::memcpy(&bits, &v, 8);
        PutU64(bits);
    }

    void PutBytes(const void* src, int n) {
        if (n <= 0) return;
        Require(n);
        std::memcpy(buf_ + idx_, src, static_cast<size_t>(n));
        idx_ += n;
    }

private:
    void Require(int n) const {
        if (cap_ - idx_ < n) throw ProtocolError("写入失败：缓冲区空间不足");
    }

    uint8_t* buf_;
    int cap_;
    int idx_;
};

// ---------------- 读取 ----------------
class ByteReader {
public:
    // invalid 对应 C# 的 invalidIndex：越过它即判定越界
    ByteReader(const uint8_t* buffer, int capacity, int index = 0, int invalid = -1)
        : buf_(buffer), cap_(capacity), idx_(index), invalid_(invalid < 0 ? capacity : invalid) {}

    int index() const { return idx_; }
    int remaining() const { return cap_ - idx_; }
    const uint8_t* data() const { return buf_; }

    uint8_t GetU8() {
        Require(1);
        return buf_[idx_++];
    }
    int8_t GetI8() { return static_cast<int8_t>(GetU8()); }
    bool GetBool() { return GetU8() != 0; }

    uint16_t GetU16() {
        Require(2);
        uint16_t v = static_cast<uint16_t>((buf_[idx_] << 8) | buf_[idx_ + 1]);
        idx_ += 2;
        CheckInvalid();
        return v;
    }
    int16_t GetI16() { return static_cast<int16_t>(GetU16()); }

    uint32_t GetU32() {
        Require(4);
        uint32_t v = (static_cast<uint32_t>(buf_[idx_]) << 24) |
                     (static_cast<uint32_t>(buf_[idx_ + 1]) << 16) |
                     (static_cast<uint32_t>(buf_[idx_ + 2]) << 8) |
                     static_cast<uint32_t>(buf_[idx_ + 3]);
        idx_ += 4;
        CheckInvalid();
        return v;
    }
    int32_t GetI32() { return static_cast<int32_t>(GetU32()); }

    uint64_t GetU64() {
        Require(8);
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | static_cast<uint64_t>(buf_[idx_ + i]);
        idx_ += 8;
        CheckInvalid();
        return v;
    }
    int64_t GetI64() { return static_cast<int64_t>(GetU64()); }

    float GetF32() {
        uint32_t bits = GetU32();
        float v;
        std::memcpy(&v, &bits, 4);
        return v;
    }
    double GetF64() {
        uint64_t bits = GetU64();
        double v;
        std::memcpy(&v, &bits, 8);
        return v;
    }

    void GetBytes(void* dst, int n) {
        if (n <= 0) return;
        Require(n);
        std::memcpy(dst, buf_ + idx_, static_cast<size_t>(n));
        idx_ += n;
        CheckInvalid();
    }
    const uint8_t* Current() const { return buf_ + idx_; }
    void Skip(int n) {
        Require(n);
        idx_ += n;
        CheckInvalid();
    }

private:
    void Require(int n) const {
        if (cap_ - idx_ < n) throw ProtocolError("反序列化失败：剩余数据字节数不足");
    }
    void CheckInvalid() const {
        if (idx_ > invalid_) throw ProtocolError("下标越界");
    }

    const uint8_t* buf_;
    int cap_;
    int idx_;
    int invalid_;
};

// ---------------- 缓冲池 ----------------
// 分档与 C# BytesPool 一致，避免频繁分配
class BytesPool {
public:
    static BytesPool& Instance();

    Bytes Get(int length);
    void Return(Bytes&& buffer);

private:
    BytesPool();
    int ClassOf(int length) const;

    std::vector<int> sizes_;
    std::unordered_map<int, std::vector<Bytes>> pools_;
    std::mutex mutex_;
};

}  // namespace ens
