#include "ens/key_library.hpp"

#include <cstring>

#include "ens/instance.hpp"
#include "ens/log.hpp"
#include "ens/time.hpp"

namespace ens {

void KeyLibrary::Track(Delivery delivery, uint16_t key, uint8_t messageType, const uint8_t* source, int bodyStart,
                       int bodyLength) {
    if (delivery == Delivery::Unreliable) return;

    Bytes body(static_cast<size_t>(bodyLength));
    if (bodyLength > 0) std::memcpy(body.data(), source + bodyStart, static_cast<size_t>(bodyLength));

    if (delivery == Delivery::Strive) {
        StriveKey k;
        k.nextSendTime = EnsInstance::StriveKeySendInterval + time::timeMs();
        k.sendCountLeft = EnsInstance::StriveKeyResendCount;
        k.messageType = messageType;
        k.delivery = key;
        k.body = std::move(body);
        striveKeys_[key] = std::move(k);
    } else if (delivery == Delivery::Reliable) {
        ReliableKey k;
        k.state = KeyState::TobeConfirmed;
        k.toConfirmIntervalLeft = time::timeMs() + EnsInstance::UnconfirmedKeySendInterval;
        k.confirmedExistingSource = EnsInstance::ReliableKeyExistTime + time::timeMs();
        k.messageType = messageType;
        k.delivery = key;
        k.body = std::move(body);
        reliableKeys_[key] = std::move(k);
    }
}

void KeyLibrary::Update() {
    int64_t now = time::timeMs();
    if (!respKeys_.empty()) {
        toRemove_.clear();
        for (auto& kv : respKeys_)
            if (kv.second < now) toRemove_.push_back(kv.first);
        for (uint16_t k : toRemove_) respKeys_.erase(k);
    }

    if (!striveKeys_.empty()) {
        toRemove_.clear();
        for (auto& kv : striveKeys_) {
            StriveKey& k = kv.second;
            if (now > k.nextSendTime) {
                if (buffer_) SendSerialized(*buffer_, k.body.data(), static_cast<int>(k.body.size()));
                k.nextSendTime = now + EnsInstance::StriveKeySendInterval;
                k.sendCountLeft -= 1;
                if (k.sendCountLeft == 0) toRemove_.push_back(kv.first);
            }
        }
        for (uint16_t id : toRemove_) striveKeys_.erase(id);
    }

    if (!reliableKeys_.empty()) {
        toRemove_.clear();
        for (auto& kv : reliableKeys_) {
            ReliableKey& k = kv.second;
            if (k.state == KeyState::TobeConfirmed) {
                if (now > k.confirmedExistingSource) {
                    k.state = KeyState::End;
                    LogError("信息未得到确认：type=" + std::to_string(k.messageType) +
                             ",delivery=" + std::to_string(k.delivery));
                }
                if (now > k.toConfirmIntervalLeft) {
                    k.toConfirmIntervalLeft = now + EnsInstance::UnconfirmedKeySendInterval;
                    if (buffer_) SendSerialized(*buffer_, k.body.data(), static_cast<int>(k.body.size()));
                }
            } else if (k.state == KeyState::ConfirmedExisting) {
                if (now > k.confirmedExistingSource) k.state = KeyState::End;
            }
            if (k.state == KeyState::End) toRemove_.push_back(kv.first);
        }
        for (uint16_t id : toRemove_) reliableKeys_.erase(id);
    }
}

void KeyLibrary::Clear() {
    striveKeys_.clear();
    reliableKeys_.clear();
    respKeys_.clear();
}

void KeyLibrary::OnRecvData(const uint8_t* src, const Segment& segment, bool& skip) {
    int start = segment.start + 1;
    uint16_t deliveryKey = static_cast<uint16_t>((src[start] << 8) | src[start + 1]);
    Delivery deliveryType = DeliverySource::IdToDelivery(deliveryKey);

    if (deliveryType == Delivery::Unreliable) {
        skip = false;
        return;
    }
    if (DeliverySource::IsResponse(deliveryKey)) {  // A 收到 B 对 A 的回应
        skip = true;
        deliveryKey = DeliverySource::ResponseToMessage(deliveryKey);
        auto it = reliableKeys_.find(deliveryKey);
        if (it != reliableKeys_.end() && it->second.state == KeyState::TobeConfirmed)
            it->second.state = KeyState::ConfirmedExisting;
        return;
    }

    // B 收到 A 的关键消息：去重 + 回执（Strive 不回执）
    auto it = respKeys_.find(deliveryKey);
    if (it == respKeys_.end()) {
        skip = false;
        respKeys_[deliveryKey] = EnsInstance::ReceiverKeyExistTime + time::timeMs();
    } else {
        skip = true;
    }
    if (deliveryType != Delivery::Strive && buffer_) {
        SendFrame(*buffer_, src[segment.start], DeliverySource::MessageToResponse(deliveryKey));
    }
}

}  // namespace ens
