// 帧层：发送缓冲、帧编码（分隔符 + 1 字节长度）与帧切分
//
// 线上帧格式：
//   [0xFE *5][header:1][delivery:2 BE][body...][len:1][0xFE *3]
//   len = header + delivery + body 的字节数（不含长度字节本身）
//   上限 kMaxFrameBodyLength = 253：1 字节长度不能取 254，254 即分隔符 0xFE
//   一帧在线上最多占 5 + 253 + 1 + 3 = 262 字节
//   一次 send 可包含多帧（各帧自带首尾分隔符，共享中间边界）
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

#include "ens/buffer.hpp"
#include "ens/config.hpp"
#include "ens/frame_diag.hpp"
#include "ens/log.hpp"
#include "ens/proto.hpp"

namespace ens {

class SendBuffer {
public:
    using SendFn = std::function<void(uint8_t*, int)>;

    explicit SendBuffer(SendFn onSend) : onSend_(std::move(onSend)), bytes_(kMaxFrameLength) {
        indexStart = 0;
        while (indexStart < kStartSeparatorLength) bytes_[indexStart++] = kSeparator;
    }

    uint8_t* data() { return bytes_.data(); }
    int capacity() const { return static_cast<int>(bytes_.size()); }

    // 空间不足则先把已写内容发出去，再从分隔符后重新开始
    void RequireLength(int length) {
        if (kMaxFrameLength - indexStart > length) return;
        if (Empty()) return;
        onSend_(bytes_.data(), indexStart);
        indexStart = kStartSeparatorLength;
    }

    void AddSeparator() {
        int end = indexStart + kEndSeparatorLength;
        while (indexStart < end) bytes_[indexStart++] = kSeparator;
    }

    void Flush() {
        if (Empty()) return;
        onSend_(bytes_.data(), indexStart);
        indexStart = kStartSeparatorLength;
    }

    void Clear() { indexStart = kStartSeparatorLength; }
    bool Empty() const { return indexStart <= kStartSeparatorLength; }

    int indexStart = 0;

private:
    SendFn onSend_;
    Bytes bytes_;
};

// ---- 编译期判断 body 是否自带 Length() ----
template <class B, class = void>
struct HasLength : std::false_type {};
template <class B>
struct HasLength<B, std::void_t<decltype(std::declval<const B&>().Length())>> : std::true_type {};

template <class B>
int BodyLength(const B& b) {
    if constexpr (HasLength<B>::value) return b.Length();
    else return B::kLength;
}

// 长度编码：1 字节直接存放
// 上限 253 的原因：254 (0xFE) 是分隔符，长度字节取 254 会与帧尾分隔符连成 4 个 0xFE，
// 被分割器当作边界吞掉，导致该帧长度校验失败
inline uint8_t LengthToByte(int value) {
    if (value < 0 || value > kMaxFrameBodyLength) {
        throw ProtocolError("帧长度超限：" + std::to_string(value) + "，上限 " +
                            std::to_string(kMaxFrameBodyLength));
    }
    return static_cast<uint8_t>(value);
}
inline int ByteToLength(uint8_t value) { return static_cast<int>(value); }

// 写一个完整帧。body 按值传入，delivery 字段在此覆写
// 长度超限时把 indexStart 回滚到写入前，确保半截数据不会进入发送队列
template <class Body>
bool SendFrame(SendBuffer& sb, uint16_t deliveryId, Body body) {
    body.delivery = deliveryId;
    int bodyLength = BodyLength(body);
    if (bodyLength > kMaxFrameBodyLength) {
        LogError("帧长度超限：" + std::to_string(bodyLength) + " > " +
                 std::to_string(kMaxFrameBodyLength) + "，已丢弃");
        return false;
    }
    sb.RequireLength(bodyLength + 8);
    int bytesStart = sb.indexStart;
    int written = 0;
    try {
        ByteWriter w(sb.data(), sb.capacity(), bytesStart);
        body.Write(w);
        written = w.index() - bytesStart;
    } catch (const std::exception& e) {
        sb.indexStart = bytesStart;  // 回滚：半截字节不能留在缓冲里
        LogCaught(e);
        return false;
    }
    if (written > kMaxFrameBodyLength) {
        sb.indexStart = bytesStart;
        LogError("帧长度超限（实际写入 " + std::to_string(written) + " > " +
                 std::to_string(kMaxFrameBodyLength) + "），已丢弃");
        return false;
    }
    sb.indexStart = bytesStart + written;
#if ENS_DEBUG_FRAME_CHECK
    // 开发期护栏：body 内 3 连 0xFE 会让接收端把该帧误切成两段后丢弃
    if (!CheckFrameSeparator(sb.data() + bytesStart, written)) {
#if ENS_STRICT_FRAME_CHECK
        sb.indexStart = bytesStart;  // 严格模式：不发出去，暴露为显式失败
        return false;
#endif
    }
#endif
    sb.data()[sb.indexStart++] = LengthToByte(written);
    sb.AddSeparator();
    return true;
}

// 无消息体的帧（重传应答帧等）：[type][delivery][len][分隔符]
inline bool SendFrame(SendBuffer& sb, uint8_t messageType, uint16_t delivery) {
    sb.RequireLength(3 + 8);
    int bytesStart = sb.indexStart;
    ByteWriter w(sb.data(), sb.capacity(), bytesStart);
    w.PutU8(messageType);
    w.PutU16(delivery);
    sb.indexStart = w.index();

    int length = sb.indexStart - bytesStart;
    sb.data()[sb.indexStart++] = LengthToByte(length);
    sb.AddSeparator();
    return true;
}

// 直接发送已序列化好的包字节（KeyLibrary 重传用）
// 重传内容来自已成功入队的帧，正常不会超限；仍做校验，超限直接丢弃
inline bool SendSerialized(SendBuffer& sb, const uint8_t* body, int length) {
    if (length < 0 || length > kMaxFrameBodyLength) {
        LogError("帧长度超限（重传包 " + std::to_string(length) + " > " +
                 std::to_string(kMaxFrameBodyLength) + "），已丢弃");
        return false;
    }
    sb.RequireLength(length + 8);
    if (length > 0) {
        std::memcpy(sb.data() + sb.indexStart, body, static_cast<size_t>(length));
        sb.indexStart += length;
    }
    sb.data()[sb.indexStart++] = LengthToByte(length);
    sb.AddSeparator();
    return true;
}

// 把一次收到的字节流切成一帧帧，返回的 Segment 指向 data，不含长度尾巴
inline std::vector<Segment> ExtractData(const uint8_t* data, int length, bool raw = false) {
    std::vector<Segment> out;
    std::vector<Segment> candidates;
    if (!data || length <= 0) return out;

    // 1) 按分隔符切分，仅连续 >=3 个分隔符才算有效边界
    int start = 0;
    while (length > start && data[start] == kSeparator) ++start;
    for (int i = start; i < length; ++i) {
        if (data[i] != kSeparator) continue;
        int run = 1;
        while (i + 1 < length && data[i + 1] == kSeparator) {
            ++run;
            ++i;
        }
        if (run >= 3) {
            int segStart = i - run + 1;
            if (segStart > start) candidates.emplace_back(start, segStart - start);
            start = i + 1;
        }
    }
    if (raw) return candidates;
    if (candidates.empty()) return out;

    // 2) 从右往左合并被误切的分段，并用尾部长度字段校验
    int idx = static_cast<int>(candidates.size()) - 1;
    while (idx >= 0) {
        int checkStart = candidates[idx].start;
        int checkTotal = candidates[idx].length;
        int mergeIdx = idx - 1;
        bool emitted = false;
        while (true) {
            if (checkTotal < 4) break;  // 最小帧 = header1 + delivery2 + len1
            int lenIdx = checkStart + checkTotal - 1;
            int declared = ByteToLength(data[lenIdx]);
            if (checkTotal == declared + 1) {
                out.emplace_back(checkStart, declared);
                emitted = true;
                break;
            }
            if (checkTotal < declared + 1) {
                if (mergeIdx < 0) break;
                checkStart = candidates[mergeIdx].start;
                checkTotal += candidates[mergeIdx].length;
                --mergeIdx;
            } else {
                break;  // 长度超限：传输错误，放弃该段
            }
        }
        (void)emitted;
        idx = mergeIdx;
    }
    std::reverse(out.begin(), out.end());  // 恢复字节流原始顺序
    return out;
}

}  // namespace ens
