// 与 Unity 数学类型逐字节等价的 POD 结构
// 字段顺序、宽度必须与 C# 完全一致，否则序列化字节不同
#pragma once

#include <cstdint>

namespace ens {

struct Vector2 {
    float x = 0.f, y = 0.f;
};

struct Vector3 {
    float x = 0.f, y = 0.f, z = 0.f;
};

struct Vector4 {
    float x = 0.f, y = 0.f, z = 0.f, w = 0.f;
};

struct Vector2Int {
    int32_t x = 0, y = 0;
};

struct Vector3Int {
    int32_t x = 0, y = 0, z = 0;
};

struct Quaternion {
    float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};

}  // namespace ens
