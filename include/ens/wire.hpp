// 线格式定义（Wire）：每个可传输类型一份字节规则
//
// 设计要点（与 C# 那套生成器等价，但由编译器完成实例化）：
//   - 主模板故意让未特化类型编译失败 —— 不提供 memcpy 兜底
//     原因：协议是大端序，memcpy 在本机小端内存上会字节反序
//   - 特化 = 手写该类型的字节格式（对应 C# 的 XxxSerializer）
//   - kFixedSize < 0 表示变长，用于编译期计算 RPC 参数区大小
#pragma once

#include <cstdint>
#include <string>

#include "ens/buffer.hpp"
#include "ens/config.hpp"
#include "ens/math.hpp"

namespace ens {

template <class>
inline constexpr bool always_false = false;

template <class T>
struct Wire {
    static_assert(always_false<T>,
                  "该类型没有线格式定义：请为它特化 ens::Wire<T>（大端序，禁止直接内存拷贝）");
    static constexpr int kFixedSize = -1;
    static void Write(const T&, ByteWriter&) {}
    static T Read(ByteReader&) { return T{}; }
};

// ---- 标量 ----
template <>
struct Wire<bool> {
    static constexpr int kFixedSize = 1;
    static void Write(bool v, ByteWriter& w) { w.PutBool(v); }
    static bool Read(ByteReader& r) { return r.GetBool(); }
};

template <>
struct Wire<int8_t> {
    static constexpr int kFixedSize = 1;
    static void Write(int8_t v, ByteWriter& w) { w.PutI8(v); }
    static int8_t Read(ByteReader& r) { return r.GetI8(); }
};

template <>
struct Wire<uint8_t> {
    static constexpr int kFixedSize = 1;
    static void Write(uint8_t v, ByteWriter& w) { w.PutU8(v); }
    static uint8_t Read(ByteReader& r) { return r.GetU8(); }
};

template <>
struct Wire<int16_t> {
    static constexpr int kFixedSize = 2;
    static void Write(int16_t v, ByteWriter& w) { w.PutI16(v); }
    static int16_t Read(ByteReader& r) { return r.GetI16(); }
};

template <>
struct Wire<uint16_t> {
    static constexpr int kFixedSize = 2;
    static void Write(uint16_t v, ByteWriter& w) { w.PutU16(v); }
    static uint16_t Read(ByteReader& r) { return r.GetU16(); }
};

template <>
struct Wire<int32_t> {
    static constexpr int kFixedSize = 4;
    static void Write(int32_t v, ByteWriter& w) { w.PutI32(v); }
    static int32_t Read(ByteReader& r) { return r.GetI32(); }
};

template <>
struct Wire<uint32_t> {
    static constexpr int kFixedSize = 4;
    static void Write(uint32_t v, ByteWriter& w) { w.PutU32(v); }
    static uint32_t Read(ByteReader& r) { return r.GetU32(); }
};

template <>
struct Wire<int64_t> {
    static constexpr int kFixedSize = 8;
    static void Write(int64_t v, ByteWriter& w) { w.PutI64(v); }
    static int64_t Read(ByteReader& r) { return r.GetI64(); }
};

template <>
struct Wire<uint64_t> {
    static constexpr int kFixedSize = 8;
    static void Write(uint64_t v, ByteWriter& w) { w.PutU64(v); }
    static uint64_t Read(ByteReader& r) { return r.GetU64(); }
};

template <>
struct Wire<float> {
    static constexpr int kFixedSize = 4;
    static void Write(float v, ByteWriter& w) { w.PutF32(v); }
    static float Read(ByteReader& r) { return r.GetF32(); }
};

template <>
struct Wire<double> {
    static constexpr int kFixedSize = 8;
    static void Write(double v, ByteWriter& w) { w.PutF64(v); }
    static double Read(ByteReader& r) { return r.GetF64(); }
};

// ---- 字符串：1 字节 UTF-8 长度头 + 内容，上限 255 字节（对齐 C# StringSerializer）----
template <>
struct Wire<std::string> {
    static constexpr int kFixedSize = -1;

    static void Write(const std::string& v, ByteWriter& w) {
        if (v.size() > static_cast<size_t>(kMaxStringBytes))
            throw ProtocolError("字符串过长：UTF-8 需 " + std::to_string(v.size()) + " 字节，上限 255");
        w.PutU8(static_cast<uint8_t>(v.size()));
        if (!v.empty()) w.PutBytes(v.data(), static_cast<int>(v.size()));
    }

    static std::string Read(ByteReader& r) {
        uint8_t len = r.GetU8();
        if (len == 0) return std::string();
        if (r.remaining() < len) throw ProtocolError("反序列化 string 失败：长度标识超出剩余数据");
        std::string s(reinterpret_cast<const char*>(r.Current()), len);
        r.Skip(len);
        return s;
    }
};

// ---- 数学类型：字段顺序与 C# 序列化器完全一致 ----
template <>
struct Wire<Vector2> {
    static constexpr int kFixedSize = 8;
    static void Write(const Vector2& v, ByteWriter& w) {
        Wire<float>::Write(v.x, w);
        Wire<float>::Write(v.y, w);
    }
    static Vector2 Read(ByteReader& r) {
        Vector2 v;
        v.x = Wire<float>::Read(r);
        v.y = Wire<float>::Read(r);
        return v;
    }
};

template <>
struct Wire<Vector3> {
    static constexpr int kFixedSize = 12;
    static void Write(const Vector3& v, ByteWriter& w) {
        Wire<float>::Write(v.x, w);
        Wire<float>::Write(v.y, w);
        Wire<float>::Write(v.z, w);
    }
    static Vector3 Read(ByteReader& r) {
        Vector3 v;
        v.x = Wire<float>::Read(r);
        v.y = Wire<float>::Read(r);
        v.z = Wire<float>::Read(r);
        return v;
    }
};

template <>
struct Wire<Vector4> {
    static constexpr int kFixedSize = 16;
    static void Write(const Vector4& v, ByteWriter& w) {
        Wire<float>::Write(v.x, w);
        Wire<float>::Write(v.y, w);
        Wire<float>::Write(v.z, w);
        Wire<float>::Write(v.w, w);
    }
    static Vector4 Read(ByteReader& r) {
        Vector4 v;
        v.x = Wire<float>::Read(r);
        v.y = Wire<float>::Read(r);
        v.z = Wire<float>::Read(r);
        v.w = Wire<float>::Read(r);
        return v;
    }
};

template <>
struct Wire<Vector2Int> {
    static constexpr int kFixedSize = 8;
    static void Write(const Vector2Int& v, ByteWriter& w) {
        Wire<int32_t>::Write(v.x, w);
        Wire<int32_t>::Write(v.y, w);
    }
    static Vector2Int Read(ByteReader& r) {
        Vector2Int v;
        v.x = Wire<int32_t>::Read(r);
        v.y = Wire<int32_t>::Read(r);
        return v;
    }
};

template <>
struct Wire<Vector3Int> {
    static constexpr int kFixedSize = 12;
    static void Write(const Vector3Int& v, ByteWriter& w) {
        Wire<int32_t>::Write(v.x, w);
        Wire<int32_t>::Write(v.y, w);
        Wire<int32_t>::Write(v.z, w);
    }
    static Vector3Int Read(ByteReader& r) {
        Vector3Int v;
        v.x = Wire<int32_t>::Read(r);
        v.y = Wire<int32_t>::Read(r);
        v.z = Wire<int32_t>::Read(r);
        return v;
    }
};

// Quaternion = x+y+z+w，每个 float 4 字节，共 16 字节
// 与 C# QuaternionSerializer 统一为 4 个 float（此前 C# 侧误用 DoubleSerializer 写 32 字节，
// 且反序列化只校验 16 字节，已同步修正）
template <>
struct Wire<Quaternion> {
    static constexpr int kFixedSize = 16;
    static void Write(const Quaternion& v, ByteWriter& w) {
        Wire<float>::Write(v.x, w);
        Wire<float>::Write(v.y, w);
        Wire<float>::Write(v.z, w);
        Wire<float>::Write(v.w, w);
    }
    static Quaternion Read(ByteReader& r) {
        Quaternion v;
        v.x = Wire<float>::Read(r);
        v.y = Wire<float>::Read(r);
        v.z = Wire<float>::Read(r);
        v.w = Wire<float>::Read(r);
        return v;
    }
};

// ---- 编译期累加参数区大小；任一变长则返回 -1 ----
constexpr int AddFixedSize(int a, int b) { return (a < 0 || b < 0) ? -1 : a + b; }

template <class... A>
constexpr int WireFixedSize() {
    int total = 0;
    ((total = AddFixedSize(total, Wire<A>::kFixedSize)), ...);
    return total;
}

}  // namespace ens
