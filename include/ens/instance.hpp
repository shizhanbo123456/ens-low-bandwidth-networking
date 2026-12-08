// 全局运行时状态与事件（对齐 C# EnsInstance）
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace ens {

// C# 用 Action/Action<T> 事件；这里用可累加的函数容器
template <class... Args>
class Event {
public:
    using Handler = std::function<void(Args...)>;

    Event& operator+=(Handler h) {
        handlers_.push_back(std::move(h));
        return *this;
    }
    void Invoke(Args... args) const {
        for (const auto& h : handlers_) h(args...);
    }
    bool Empty() const { return handlers_.empty(); }

private:
    std::vector<Handler> handlers_;
};

class EnsConnection;
class EnsServer;
class EnsClient;
class EnsHost;
class LocalClient;

class EnsInstance {
public:
    // 配置（由 EnsEntry::Init 写入）
    static bool enableBitTransform;
    static bool DevelopmentDebug;

    static int64_t DisconnectThreshold;   // 毫秒：超过此时间未收到消息即断线
    static int64_t HeartbeatMsgInterval;  // 毫秒：心跳间隔
    static int64_t ReliableKeyExistTime;
    static int64_t UnconfirmedKeySendInterval;
    static int64_t ReceiverKeyExistTime;
    static int64_t StriveKeySendInterval;
    static int StriveKeyResendCount;

    // 运行时状态
    static int16_t LocalClientId;
    static int32_t PresentRoomId;
    static int32_t LocalClientDelay;  // 单程延迟（毫秒）
    static int64_t ServerTimeMs;      // 估算的服务器单调毫秒
    static int frameRate;

    // 事件
    static Event<> OnConnectionRejected;
    static Event<> OnServerConnect;
    static Event<> OnServerDisconnect;
    static Event<int16_t> OnClientJoin;
    static Event<int16_t> OnClientExit;
    static Event<> OnCreateRoom;
    static Event<> OnJoinRoom;
    static Event<> OnExitRoom;

    // 实例
    static std::shared_ptr<EnsServer> Server;
    static std::shared_ptr<EnsClient> Client;
    static std::shared_ptr<EnsHost> Host;

    // 事件去重（对齐 C# 的 RoomExitInvoke / ServerDisconnectInvoke / ClientConnectRejected）
    static bool RoomExitInvoke;
    static bool ServerDisconnectInvoke;
    static bool ClientConnectRejected;
};

}  // namespace ens
