// 帧层开发期诊断：检测会被分帧器误判为边界的内容
//
// 背景：分帧器把「连续 >=3 个 0xFE」当作帧边界。若 body 内出现 3 连 0xFE
// （例如 int32 = -16843010 的大端字节、float 的 NaN 位模式、压缩/加密数据块），
// 接收端会把一帧切成两段，长度校验失败后整帧丢弃，且会连带吞掉前面的候选段。
//
// 注意：单个 0xFE 完全合法，只有 3 连才有问题。UTF-8 编码不会产生 0xFE，
// 所以 string 参数天然免疫，风险集中在整数极值、NaN 与原始二进制块。
//
// 这里只做「提前发现 + 定位」，不改变线格式；彻底免疫需要长度前移或字节转义。
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "ens/config.hpp"
#include "ens/log.hpp"

namespace ens {

// 返回第一个 3 连 0xFE 的首字节偏移，没有则 -1
inline int FindTripleSeparator(const uint8_t* data, int length) {
    int run = 0;
    for (int i = 0; i < length; ++i) {
        if (data[i] != kSeparator) {
            run = 0;
            continue;
        }
        if (++run >= 3) return i - 2;
    }
    return -1;
}

// 打印命中点前后若干字节，便于人工定位
inline std::string HexWindow(const uint8_t* data, int length, int center) {
    int from = center - 4 < 0 ? 0 : center - 4;
    int to = center + 7 > length ? length : center + 7;
    std::string s;
    char buf[8];
    for (int i = from; i < to; ++i) {
        std::snprintf(buf, sizeof(buf), "%02X ", static_cast<unsigned>(data[i]));
        s += buf;
    }
    return s;
}

// 发送前检查一帧（frame 指向帧起始，written 为 header+delivery+body 的字节数）
// 返回 true 表示可安全发送
inline bool CheckFrameSeparator(const uint8_t* frame, int written) {
    int hit = FindTripleSeparator(frame, written);
    if (hit < 0) return true;
    // F 消息布局：[header][delivery:2][rpcId][paramLen][param...]，顺手带出 rpcId 便于定位
    std::string who;
    if (written >= 4 && frame[0] == header::F) {
        who = "（rpcId=" + std::to_string(frame[3]) + "）";
    }
    LogError("帧内含 3 连 0xFE" + who + "（帧内偏移 " + std::to_string(hit) + "，帧长 " +
             std::to_string(written) + "），接收端会误切并丢弃该帧");
    LogError("  上下文 " + HexWindow(frame, written, hit));
    return false;
}

}  // namespace ens
