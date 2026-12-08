// 关键消息重传（对齐 C# KeyLibrary）
//   Unreliable：发一次，不等回应
//   Strive    ：连发 N 次，接收端按 deliveryId 去重
//   Reliable  ：重发直到收到应答或超时，接收端去重并回应答
#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ens/buffer.hpp"
#include "ens/delivery.hpp"
#include "ens/frame.hpp"

namespace ens {

class KeyLibrary {
public:
    KeyLibrary(SendBuffer* buffer, DeliverySource* source) : buffer_(buffer), source_(source) {}

    // 登记需要重传的包：刚写好的帧字节留一份
    void Track(Delivery delivery, uint16_t key, uint8_t messageType, const uint8_t* source, int bodyStart,
               int bodyLength);
    void Update();
    void Clear();
    // 返回 skip=true 表示上层不必再处理（应答帧或重复帧）
    void OnRecvData(const uint8_t* src, const Segment& segment, bool& skip);

private:
    enum class KeyState { TobeConfirmed, ConfirmedExisting, End };

    struct StriveKey {
        int64_t nextSendTime = 0;
        int sendCountLeft = 0;
        uint8_t messageType = 0;
        uint16_t delivery = 0;
        Bytes body;
    };

    struct ReliableKey {
        KeyState state = KeyState::TobeConfirmed;
        int64_t toConfirmIntervalLeft = 0;
        int64_t confirmedExistingSource = 0;
        uint8_t messageType = 0;
        uint16_t delivery = 0;
        Bytes body;
    };

    SendBuffer* buffer_ = nullptr;
    DeliverySource* source_ = nullptr;
    std::unordered_map<uint16_t, StriveKey> striveKeys_;
    std::unordered_map<uint16_t, ReliableKey> reliableKeys_;
    std::unordered_map<uint16_t, int64_t> respKeys_;  // value = 过期时刻
    std::vector<uint16_t> toRemove_;
};

}  // namespace ens
