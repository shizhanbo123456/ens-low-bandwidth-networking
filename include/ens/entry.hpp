// 消息分发与对外入口（对齐 C# MessageHandler* / EnsEntry / *EventRegister）
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

#include "ens/frame.hpp"
#include "ens/node.hpp"
#include "ens/room.hpp"

namespace ens {

// ---------------- 消息头分发 ----------------
class MessageHandlerClient {
public:
    using Handler = std::function<void(const uint8_t*, const Segment&)>;
    static void Regist(uint8_t header, Handler handler);
    static void RegistAny(Handler handler);
    static void Invoke(const uint8_t* src, const Segment& segment);
};

class MessageHandlerServer {
public:
    using Handler = std::function<void(EnsConnection*, const uint8_t*, const Segment&)>;
    static void Regist(uint8_t header, Handler handler);
    static void RegistAny(Handler handler);
    static void Invoke(EnsConnection* conn, const uint8_t* src, const Segment& segment);
};

// ---------------- 客户端房间事件中心 ----------------
class ClientRoomEventCenter {
public:
    static void Register(int32_t type, std::function<void(const std::string&)> action);
    static void TrigEvent(int32_t type, const std::string& content);
    static void TrigRpcEvent(Delivery delivery, int32_t header, const std::string& content);
};

class ClientRoomManagerEventCenter {
public:
    static void Register(int32_t type, std::function<void(const std::string&)> action);
    static void TrigEvent(int32_t type, const std::string& content);
    static void TrigRpcEvent(Delivery delivery, int32_t header, const std::string& content);
};

// ---------------- 对外入口 ----------------
class EnsEntry {
public:
    enum class NetworkMode { None, Client, Host, Server };

    static std::string IP;
    static int Port;
    static NetworkMode networkMode;

    static ConcurrentType recvMode;

    static int KeyExistTime;
    static int KeySendInterval;
    static int RKeyExistTime;
    static int StriveKeySendInterval;
    static int StriveKeyResendCount;

    static bool EnableBitTransform;
    static bool DevelopmentDebug;
    static int DisconnectThreshold;
    static int HeartbeatMsgInterval;

    // 注册内置消息处理器（幂等）
    static void Init();

    static void Update();
    static void FlushSendBufferNow();

    static void StartHost();
    static void StartClient();
    static void StartServer();
    static void SetServerListening(bool listening);
    static void ShutDown();

    static void CreateRoom();
    static void ExitRoom();
    static void JoinRoom(int32_t roomId);

private:
    static void SendRoomMessage(uint8_t type, bool hasParam, int32_t param);
    static bool ParseEndpoint();
};

}  // namespace ens
