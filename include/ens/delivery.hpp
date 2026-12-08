// 传输语义与 deliveryId 编码
// 编码区间（必须与 C# DeliverySource 一致）：
//   0        Unreliable
//   1..20000 Strive
//   20001..30000 Reliable
//   30001..40000 Reliable 的应答
#pragma once

#include <cstdint>

namespace ens {

enum class Delivery { Unreliable = 0, Strive = 1, Reliable = 2 };

class DeliverySource {
public:
    DeliverySource() = default;
    // 池化在 C# 里只是性能细节，这里每个连接持有一个实例，语义一致
    static DeliverySource Create() { return DeliverySource(); }

    uint16_t DeliveryToId(Delivery d) {
        switch (d) {
            case Delivery::Unreliable:
                return 0;
            case Delivery::Strive:
                strive_++;
                if (strive_ > 20000) strive_ = 1;
                return static_cast<uint16_t>(strive_);
            case Delivery::Reliable:
                reliable_++;
                if (reliable_ > 30000) reliable_ = 20001;
                return static_cast<uint16_t>(reliable_);
        }
        throw std::runtime_error("Delivery 随机数产生器检测到未知类型");
    }

    static Delivery IdToDelivery(uint16_t b) {
        if (b == 0) return Delivery::Unreliable;
        if (b >= 1 && b <= 20000) return Delivery::Strive;
        if (b >= 20001 && b <= 40000) return Delivery::Reliable;
        throw std::runtime_error(std::to_string(b) + " 无对应的传输类型");
    }

    static bool IsResponse(uint16_t b) { return b >= 30001 && b <= 40000; }

    static uint16_t MessageToResponse(uint16_t b) {
        if (b >= 20001 && b <= 30000) return static_cast<uint16_t>(b + 10000);
        throw std::runtime_error(std::to_string(b) + " 无对应回复");
    }

    static uint16_t ResponseToMessage(uint16_t b) {
        if (b >= 30001 && b <= 40000) return static_cast<uint16_t>(b - 10000);
        throw std::runtime_error(std::to_string(b) + " 无对应原消息");
    }

private:
    int strive_ = 1;    // 首次取值即 2，与 C# 先自增后取一致（C# 初值 1 后 ++ → 2）
    int reliable_ = 20001;
};

}  // namespace ens
