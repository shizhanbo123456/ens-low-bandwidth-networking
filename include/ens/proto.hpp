// 协议消息体：结构体自带 消息头 + delivery，与 C# MessageBody_* 一一对应
// 线上布局：[header:1][delivery:2][body...]
#pragma once

#include <cstdint>
#include <string>

#include "ens/buffer.hpp"
#include "ens/config.hpp"
#include "ens/delivery.hpp"
#include "ens/wire.hpp"

namespace ens {

// ---------------- C：服务器 → 客户端，分配 clientId ----------------
struct MsgC_SC {
    static constexpr uint8_t kHeader = header::C;
    uint16_t delivery = 0;
    int16_t clientId = 0;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutI16(clientId);
    }
    static MsgC_SC Read(ByteReader& r) {
        MsgC_SC b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 C");
        b.delivery = r.GetU16();
        b.clientId = r.GetI16();
        return b;
    }
    static constexpr int kLength = 5;
};

// ---------------- D：断开（双向同头）----------------
struct MsgD {
    static constexpr uint8_t kHeader = header::D;
    uint16_t delivery = 0;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
    }
    static MsgD Read(ByteReader& r) {
        MsgD b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 D");
        b.delivery = r.GetU16();
        return b;
    }
    static constexpr int kLength = 3;
};

// ---------------- E：房间成员事件 ----------------
struct MsgE_SC {
    static constexpr uint8_t kHeader = header::E;
    uint16_t delivery = 0;
    uint8_t eventId = 0;  // 1 加入 2 离开
    int16_t clientId = 0;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutU8(eventId);
        w.PutI16(clientId);
    }
    static MsgE_SC Read(ByteReader& r) {
        MsgE_SC b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 E");
        b.delivery = r.GetU16();
        b.eventId = r.GetU8();
        b.clientId = r.GetI16();
        return b;
    }
    static constexpr int kLength = 6;
};

// ---------------- F：Rpc 调用（双向同头）----------------
// 布局：[header:1][delivery:2][rpcId:1][paramLen:1][param...]
struct MsgF {
    static constexpr uint8_t kHeader = header::F;
    uint16_t delivery = 0;
    uint8_t rpcId = 0;
    Segment param{0, 0};             // 指向来源缓冲
    const uint8_t* paramData = nullptr;  // 发送时有效

    void Write(ByteWriter& w) const {
        if (param.length > kMaxStringBytes)
            throw ProtocolError("参数字节过长，上限 255");
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutU8(rpcId);
        w.PutU8(static_cast<uint8_t>(param.length));
        if (param.length > 0) {
            const uint8_t* src = paramData ? paramData + param.start : nullptr;
            if (!src) throw ProtocolError("Rpc 参数来源为空");
            w.PutBytes(src, param.length);
        }
    }
    static MsgF Read(ByteReader& r) {
        MsgF b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 F");
        b.delivery = r.GetU16();
        b.rpcId = r.GetU8();
        int paramLength = r.GetU8();
        if (paramLength > r.remaining()) throw ProtocolError("参数字节数超出剩余数据");
        b.paramData = r.Current();
        b.param = Segment(r.index(), paramLength);
        r.Skip(paramLength);
        return b;
    }
    int Length() const { return 5 + param.length; }
};

// ---------------- H：心跳 ----------------
struct MsgH_CS {
    static constexpr uint8_t kHeader = header::H;
    uint16_t delivery = 0;
    int32_t clientMillisecond = 0;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutI32(clientMillisecond);
    }
    static MsgH_CS Read(ByteReader& r) {
        MsgH_CS b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 H");
        b.delivery = r.GetU16();
        b.clientMillisecond = r.GetI32();
        return b;
    }
    static constexpr int kLength = 7;
};

struct MsgH_SC {
    static constexpr uint8_t kHeader = header::H;
    uint16_t delivery = 0;
    int32_t clientMillisecond = 0;
    int64_t serverMillisecond = 0;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutI32(clientMillisecond);
        w.PutI64(serverMillisecond);
    }
    static MsgH_SC Read(ByteReader& r) {
        MsgH_SC b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 H");
        b.delivery = r.GetU16();
        b.clientMillisecond = r.GetI32();
        b.serverMillisecond = r.GetI64();
        return b;
    }
    static constexpr int kLength = 15;
};

// ---------------- M / N：事件广播（结构相同，头不同）----------------
struct MsgM_CS {
    static constexpr uint8_t kHeader = header::M;
    uint16_t delivery = 0;
    int32_t type = 0;
    std::string content;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutI32(type);
        Wire<std::string>::Write(content, w);
    }
    static MsgM_CS Read(ByteReader& r) {
        MsgM_CS b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 M");
        b.delivery = r.GetU16();
        b.type = r.GetI32();
        b.content = Wire<std::string>::Read(r);
        return b;
    }
    int Length() const { return 7 + 1 + static_cast<int>(content.size()); }
};

struct MsgM_SC {
    static constexpr uint8_t kHeader = header::M;
    uint16_t delivery = 0;
    int32_t type = 0;
    std::string content;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutI32(type);
        Wire<std::string>::Write(content, w);
    }
    static MsgM_SC Read(ByteReader& r) {
        MsgM_SC b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 M");
        b.delivery = r.GetU16();
        b.type = r.GetI32();
        b.content = Wire<std::string>::Read(r);
        return b;
    }
    int Length() const { return 7 + 1 + static_cast<int>(content.size()); }
};

struct MsgN_CS {
    static constexpr uint8_t kHeader = header::N;
    uint16_t delivery = 0;
    int32_t type = 0;
    std::string content;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutI32(type);
        Wire<std::string>::Write(content, w);
    }
    static MsgN_CS Read(ByteReader& r) {
        MsgN_CS b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 N");
        b.delivery = r.GetU16();
        b.type = r.GetI32();
        b.content = Wire<std::string>::Read(r);
        return b;
    }
    int Length() const { return 7 + 1 + static_cast<int>(content.size()); }
};

struct MsgN_SC {
    static constexpr uint8_t kHeader = header::N;
    uint16_t delivery = 0;
    int32_t type = 0;
    std::string content;

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutI32(type);
        Wire<std::string>::Write(content, w);
    }
    static MsgN_SC Read(ByteReader& r) {
        MsgN_SC b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 N");
        b.delivery = r.GetU16();
        b.type = r.GetI32();
        b.content = Wire<std::string>::Read(r);
        return b;
    }
    int Length() const { return 7 + 1 + static_cast<int>(content.size()); }
};

// ---------------- R：房间增删 ----------------
// CS：仅 type==2（加入）带 int 房间号
// SC：type==0（创建）与 type==2（加入）带 int 房间号，-1 表示失败
struct MsgR_CS {
    static constexpr uint8_t kHeader = header::R;
    uint16_t delivery = 0;
    uint8_t type = 0;
    bool hasParam = false;
    int32_t param = 0;

    static bool HasParam(uint8_t t) { return t == 2; }

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutU8(type);
        if (HasParam(type)) w.PutI32(param);
    }
    static MsgR_CS Read(ByteReader& r) {
        MsgR_CS b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 R");
        b.delivery = r.GetU16();
        b.type = r.GetU8();
        if (HasParam(b.type)) {
            b.hasParam = true;
            b.param = r.GetI32();
        }
        return b;
    }
    int Length() const { return 4 + (HasParam(type) ? 4 : 0); }
};

struct MsgR_SC {
    static constexpr uint8_t kHeader = header::R;
    uint16_t delivery = 0;
    uint8_t type = 0;
    bool hasParam = false;
    int32_t param = 0;

    static bool HasParam(uint8_t t) { return t == 0 || t == 2; }

    void Write(ByteWriter& w) const {
        w.PutU8(kHeader);
        w.PutU16(delivery);
        w.PutU8(type);
        if (HasParam(type)) w.PutI32(param);
    }
    static MsgR_SC Read(ByteReader& r) {
        MsgR_SC b;
        uint8_t h = r.GetU8();
        if (h != kHeader) throw ProtocolError("消息类型不匹配：期望 R");
        b.delivery = r.GetU16();
        b.type = r.GetU8();
        if (HasParam(b.type)) {
            b.hasParam = true;
            b.param = r.GetI32();
        }
        return b;
    }
    int Length() const { return 4 + (HasParam(type) ? 4 : 0); }
};

// 帧内定位：header 在段首，delivery 在 +1，body 在 +3
struct MessageReader {
    static constexpr int kBodyOffset = 3;

    static uint8_t Header(const uint8_t* data, const Segment& s) { return data[s.start]; }

    static uint16_t Delivery(const uint8_t* data, const Segment& s) {
        ByteReader r(data, s.start + s.length, s.start + 1, s.start + 3);
        return r.GetU16();
    }

    static int BodyStart(const Segment& s) { return s.start + kBodyOffset; }
    static int BodyInvalid(const Segment& s) { return s.start + s.length; }
};

}  // namespace ens
