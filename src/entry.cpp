#include "ens/entry.hpp"

#include <mutex>
#include <vector>

#include "ens/instance.hpp"
#include "ens/log.hpp"
#include "ens/rpc.hpp"
#include "ens/time.hpp"
#include "ens/transport.hpp"

namespace ens {

namespace {

template <class Body>
Body ParseBody(const uint8_t* data, const Segment& s) {
    ByteReader r(data, s.start + s.length, s.start, s.start + s.length);
    return Body::Read(r);
}

std::mutex g_clientMutex;
std::unordered_map<uint8_t, MessageHandlerClient::Handler> g_clientEvents;
std::vector<MessageHandlerClient::Handler> g_clientAny;

std::mutex g_serverMutex;
std::unordered_map<uint8_t, MessageHandlerServer::Handler> g_serverEvents;
std::vector<MessageHandlerServer::Handler> g_serverAny;

std::mutex g_eventCenterMutex;
std::unordered_map<int32_t, std::vector<std::function<void(const std::string&)>>> g_roomEvents;
std::unordered_map<int32_t, std::vector<std::function<void(const std::string&)>>> g_roomManagerEvents;

bool g_registered = false;

}  // namespace

// ---------------- MessageHandlerClient ----------------
void MessageHandlerClient::Regist(uint8_t header, Handler handler) {
    std::lock_guard<std::mutex> lock(g_clientMutex);
    if (g_clientEvents.find(header) != g_clientEvents.end()) {
        LogInfo("重复注册消息头：" + std::to_string(header));
        return;
    }
    g_clientEvents[header] = std::move(handler);
}

void MessageHandlerClient::RegistAny(Handler handler) {
    std::lock_guard<std::mutex> lock(g_clientMutex);
    g_clientAny.push_back(std::move(handler));
}

void MessageHandlerClient::Invoke(const uint8_t* src, const Segment& segment) {
    uint8_t header = MessageReader::Header(src, segment);
    Handler handler;
    std::vector<Handler> anyHandlers;
    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        auto it = g_clientEvents.find(header);
        if (it == g_clientEvents.end()) {
            LogInfo("未注册消息头：" + std::to_string(header));
            return;
        }
        handler = it->second;
        anyHandlers = g_clientAny;
    }
    for (auto& h : anyHandlers) h(src, segment);
    handler(src, segment);
}

// ---------------- MessageHandlerServer ----------------
void MessageHandlerServer::Regist(uint8_t header, Handler handler) {
    std::lock_guard<std::mutex> lock(g_serverMutex);
    if (g_serverEvents.find(header) != g_serverEvents.end()) {
        LogInfo("重复注册消息头：" + std::to_string(header));
        return;
    }
    g_serverEvents[header] = std::move(handler);
}

void MessageHandlerServer::RegistAny(Handler handler) {
    std::lock_guard<std::mutex> lock(g_serverMutex);
    g_serverAny.push_back(std::move(handler));
}

void MessageHandlerServer::Invoke(EnsConnection* conn, const uint8_t* src, const Segment& segment) {
    uint8_t header = MessageReader::Header(src, segment);
    Handler handler;
    std::vector<Handler> anyHandlers;
    {
        std::lock_guard<std::mutex> lock(g_serverMutex);
        auto it = g_serverEvents.find(header);
        if (it == g_serverEvents.end()) {
            LogInfo("未注册消息头：" + std::to_string(header));
            return;
        }
        handler = it->second;
        anyHandlers = g_serverAny;
    }
    for (auto& h : anyHandlers) h(conn, src, segment);
    handler(conn, src, segment);
}

// ---------------- 事件中心 ----------------
namespace {

void RegisterEvent(std::unordered_map<int32_t, std::vector<std::function<void(const std::string&)>>>& table,
                   int32_t type, std::function<void(const std::string&)> action) {
    std::lock_guard<std::mutex> lock(g_eventCenterMutex);
    table[type].push_back(std::move(action));
}

void TriggerEvent(std::unordered_map<int32_t, std::vector<std::function<void(const std::string&)>>>& table,
                  int32_t type, const std::string& content) {
    std::vector<std::function<void(const std::string&)>> handlers;
    {
        std::lock_guard<std::mutex> lock(g_eventCenterMutex);
        auto it = table.find(type);
        if (it == table.end()) return;
        handlers = it->second;
    }
    for (auto& h : handlers) h(content);
}

}  // namespace

void ClientRoomEventCenter::Register(int32_t type, std::function<void(const std::string&)> action) {
    RegisterEvent(g_roomEvents, type, std::move(action));
}

void ClientRoomEventCenter::TrigEvent(int32_t type, const std::string& content) {
    TriggerEvent(g_roomEvents, type, content);
}

void ClientRoomEventCenter::TrigRpcEvent(Delivery delivery, int32_t header, const std::string& content) {
    if (!EnsInstance::Client) {
        LogError("当前状态不能发送消息");
        return;
    }
    MsgN_CS body;
    body.type = header;
    body.content = content;
    EnsInstance::Client->Send(delivery, body);
}

void ClientRoomManagerEventCenter::Register(int32_t type, std::function<void(const std::string&)> action) {
    RegisterEvent(g_roomManagerEvents, type, std::move(action));
}

void ClientRoomManagerEventCenter::TrigEvent(int32_t type, const std::string& content) {
    TriggerEvent(g_roomManagerEvents, type, content);
}

void ClientRoomManagerEventCenter::TrigRpcEvent(Delivery delivery, int32_t header, const std::string& content) {
    if (!EnsInstance::Client) {
        LogError("当前状态不能发送消息");
        return;
    }
    MsgM_CS body;
    body.type = header;
    body.content = content;
    EnsInstance::Client->Send(delivery, body);
}

// ---------------- EnsEntry ----------------
std::string EnsEntry::IP = "127.0.0.1";
int EnsEntry::Port = 65432;
EnsEntry::NetworkMode EnsEntry::networkMode = EnsEntry::NetworkMode::None;
ConcurrentType EnsEntry::recvMode = ConcurrentType::Multithreading;

int EnsEntry::KeyExistTime = 5000;
int EnsEntry::KeySendInterval = 200;
int EnsEntry::RKeyExistTime = 5000;
int EnsEntry::StriveKeySendInterval = 10;
int EnsEntry::StriveKeyResendCount = 3;

bool EnsEntry::EnableBitTransform = false;
bool EnsEntry::DevelopmentDebug = true;
int EnsEntry::DisconnectThreshold = 3000;
int EnsEntry::HeartbeatMsgInterval = 200;

namespace {

void RegisterClientHandlers() {
    // 任意消息刷新断线计时
    MessageHandlerClient::RegistAny([](const uint8_t*, const Segment&) {
        if (EnsInstance::Client)
            EnsInstance::Client->hbRecvTime = time::timeMs() + EnsInstance::DisconnectThreshold;
    });

    MessageHandlerClient::Regist(header::C, [](const uint8_t* b, const Segment& s) {
        MsgC_SC body = ParseBody<MsgC_SC>(b, s);
        EnsInstance::LocalClientId = body.clientId;
        EnsInstance::OnServerConnect.Invoke();
    });

    MessageHandlerClient::Regist(header::E, [](const uint8_t* b, const Segment& s) {
        MsgE_SC body = ParseBody<MsgE_SC>(b, s);
        if (body.eventId == 1) EnsInstance::OnClientJoin.Invoke(body.clientId);
        else if (body.eventId == 2) EnsInstance::OnClientExit.Invoke(body.clientId);
        else LogError("[E]存在错误的事件消息");
    });

    MessageHandlerClient::Regist(header::H, [](const uint8_t* b, const Segment& s) {
        MsgH_SC body = ParseBody<MsgH_SC>(b, s);
        int64_t now = static_cast<int64_t>(time::NowMs() & 0xFFFFFFFFLL);
        int64_t sent = static_cast<uint32_t>(body.clientMillisecond);
        int64_t elapsed = now - sent;
        if (elapsed < 0) elapsed += (1LL << 32);
        int64_t oneWay = elapsed >> 1;
        EnsInstance::LocalClientDelay = static_cast<int32_t>(oneWay);
        EnsInstance::ServerTimeMs = body.serverMillisecond + oneWay;
    });

    MessageHandlerClient::Regist(header::D, [](const uint8_t*, const Segment&) { EnsEntry::ShutDown(); });

    MessageHandlerClient::Regist(header::F, [](const uint8_t* b, const Segment& s) {
        MsgF body = ParseBody<MsgF>(b, s);
        RpcWire::DispatchClient(body.rpcId, b, body.param);
    });

    MessageHandlerClient::Regist(header::R, [](const uint8_t* b, const Segment& s) {
        MsgR_SC body = ParseBody<MsgR_SC>(b, s);
        switch (body.type) {
            case 0:
                EnsInstance::PresentRoomId = body.hasParam && body.param > 0 ? body.param : 0;
                EnsInstance::OnCreateRoom.Invoke();
                break;
            case 1:
                EnsInstance::PresentRoomId = 0;
                EnsInstance::OnExitRoom.Invoke();
                break;
            case 2:
                EnsInstance::PresentRoomId = body.hasParam && body.param > 0 ? body.param : 0;
                EnsInstance::OnJoinRoom.Invoke();
                break;
            default:
                LogError("未知的 R 消息 type：" + std::to_string(body.type));
                break;
        }
    });

    MessageHandlerClient::Regist(header::M, [](const uint8_t* b, const Segment& s) {
        MsgM_SC body = ParseBody<MsgM_SC>(b, s);
        ClientRoomManagerEventCenter::TrigEvent(body.type, body.content);
    });

    MessageHandlerClient::Regist(header::N, [](const uint8_t* b, const Segment& s) {
        MsgN_SC body = ParseBody<MsgN_SC>(b, s);
        ClientRoomEventCenter::TrigEvent(body.type, body.content);
    });

    // 事件去重规则（对齐 C# ForceInvokeOnce_*）
    EnsInstance::OnServerConnect += []() {
        EnsInstance::ServerDisconnectInvoke = false;
        EnsInstance::ClientConnectRejected = false;
    };
    EnsInstance::OnServerDisconnect += []() { EnsInstance::ServerDisconnectInvoke = true; };
    EnsInstance::OnCreateRoom += []() {
        if (EnsInstance::PresentRoomId > 0) EnsInstance::RoomExitInvoke = false;
    };
    EnsInstance::OnJoinRoom += []() {
        if (EnsInstance::PresentRoomId > 0) EnsInstance::RoomExitInvoke = false;
    };
    EnsInstance::OnExitRoom += []() { EnsInstance::RoomExitInvoke = true; };
}

void RegisterServerHandlers() {
    MessageHandlerServer::RegistAny([](EnsConnection* conn, const uint8_t*, const Segment&) {
        if (conn) conn->hbRecvTime = time::timeMs() + EnsInstance::DisconnectThreshold;
    });

    MessageHandlerServer::Regist(header::H, [](EnsConnection* conn, const uint8_t* b, const Segment& s) {
        MsgH_CS body = ParseBody<MsgH_CS>(b, s);
        MsgH_SC reply;
        reply.clientMillisecond = body.clientMillisecond;
        reply.serverMillisecond = time::NowMs();
        conn->Send(Delivery::Unreliable, reply);
    });

    MessageHandlerServer::Regist(header::D, [](EnsConnection* conn, const uint8_t*, const Segment&) {
        conn->ShutDown();
    });

    MessageHandlerServer::Regist(header::F, [](EnsConnection* conn, const uint8_t* b, const Segment& s) {
        MsgF body = ParseBody<MsgF>(b, s);
        int32_t roomId = conn->room == nullptr ? 0 : conn->room->RoomId;
        RpcWire::DispatchServer(conn->ClientId, roomId, body.rpcId, b, body.param);
    });

    MessageHandlerServer::Regist(header::R, [](EnsConnection* conn, const uint8_t* b, const Segment& s) {
        MsgR_CS body = ParseBody<MsgR_CS>(b, s);
        auto manager = EnsInstance::Server ? EnsInstance::Server->RoomManager : nullptr;
        if (!manager) return;
        switch (body.type) {
            case 0: {
                int32_t code = 0;
                bool created = manager->CreateRoom(conn->shared_from_this(), code);
                MsgR_SC reply;
                reply.type = 0;
                reply.hasParam = true;
                reply.param = created ? code : -1;
                conn->Send(Delivery::Reliable, reply);
                break;
            }
            case 1: {
                int32_t ignored = 0;
                manager->ExitRoom(conn->shared_from_this(), ignored);
                MsgR_SC reply;
                reply.type = 1;
                conn->Send(Delivery::Reliable, reply);
                break;
            }
            case 2: {
                if (!body.hasParam) {
                    LogError("加入房间缺少房间号");
                    return;
                }
                int32_t code = 0;
                bool joined = manager->JoinRoom(conn->shared_from_this(), body.param, code);
                MsgR_SC reply;
                reply.type = 2;
                reply.hasParam = true;
                reply.param = joined ? code : -1;
                conn->Send(Delivery::Reliable, reply);
                break;
            }
            default:
                LogError("未知的 R 消息 type：" + std::to_string(body.type));
                break;
        }
    });

    MessageHandlerServer::Regist(header::M, [](EnsConnection* conn, const uint8_t* b, const Segment& s) {
        MsgM_CS body = ParseBody<MsgM_CS>(b, s);
        auto manager = EnsInstance::Server ? EnsInstance::Server->RoomManager : nullptr;
        if (manager) manager->RecvEvent(conn->shared_from_this(), body.type, body.content);
    });

    MessageHandlerServer::Regist(header::N, [](EnsConnection* conn, const uint8_t* b, const Segment& s) {
        if (conn->room == nullptr) return;
        MsgN_CS body = ParseBody<MsgN_CS>(b, s);
        conn->room->RecvEvent(body.type, body.content);
    });
}

}  // namespace

void EnsEntry::Init() {
    if (DisconnectThreshold <= HeartbeatMsgInterval + 100)
        DisconnectThreshold = HeartbeatMsgInterval + 100;

    EnsInstance::enableBitTransform = EnableBitTransform;
    EnsInstance::DevelopmentDebug = DevelopmentDebug;
    EnsInstance::ReliableKeyExistTime = KeyExistTime;
    EnsInstance::UnconfirmedKeySendInterval = KeySendInterval;
    EnsInstance::ReceiverKeyExistTime = RKeyExistTime;
    EnsInstance::DisconnectThreshold = DisconnectThreshold;
    EnsInstance::HeartbeatMsgInterval = HeartbeatMsgInterval;
    EnsInstance::StriveKeySendInterval = StriveKeySendInterval;
    EnsInstance::StriveKeyResendCount = StriveKeyResendCount;

    ProtocolFactory::mode = recvMode;
    time::Init();

    if (!g_registered) {
        g_registered = true;
        RegisterServerHandlers();
        RegisterClientHandlers();
    }
}

void EnsEntry::Update() {
    time::Update();
    if (networkMode == NetworkMode::Host || networkMode == NetworkMode::Server) {
        if (EnsInstance::Server) {
            EnsInstance::Server->Update();
            EnsInstance::Server->FlushSendBuffer();
        }
    }
    if (networkMode == NetworkMode::Host || networkMode == NetworkMode::Client) {
        if (EnsInstance::Client) {
            EnsInstance::Client->Update();
            EnsInstance::Client->FlushSendBuffer();
        }
    }
}

void EnsEntry::FlushSendBufferNow() {
    if ((networkMode == NetworkMode::Host || networkMode == NetworkMode::Server) && EnsInstance::Server)
        EnsInstance::Server->FlushSendBuffer();
    if ((networkMode == NetworkMode::Host || networkMode == NetworkMode::Client) && EnsInstance::Client)
        EnsInstance::Client->FlushSendBuffer();
}

bool EnsEntry::ParseEndpoint() {
    if (Port < 0 || Port > 65535) {
        LogError("输入的端口有误");
        return false;
    }
    if (IP.empty()) {
        LogError("输入的 IP 有误");
        return false;
    }
    return true;
}

void EnsEntry::StartServer() {
    if (networkMode != NetworkMode::None) {
        LogWarning("已启动，关闭后才可调用");
        return;
    }
    if (!ParseEndpoint()) return;
    Init();
    networkMode = NetworkMode::Server;
    EnsInstance::Server = std::make_shared<EnsServer>(IP, Port);
}

void EnsEntry::StartClient() {
    if (networkMode != NetworkMode::None) {
        LogWarning("已启动，关闭后才可调用");
        return;
    }
    if (!ParseEndpoint()) return;
    Init();
    try {
        EnsInstance::ClientConnectRejected = true;
        networkMode = NetworkMode::Client;
        auto proto = ProtocolFactory::GetClient(IP, Port);
        EnsInstance::Client = std::make_shared<EnsClient>(proto);
    } catch (const std::exception& e) {
        LogError(std::string("客户端启动失败，IP=") + IP + " Port=" + std::to_string(Port) + " Log:" + e.what());
        ShutDown();
    }
}

void EnsEntry::StartHost() {
    if (networkMode != NetworkMode::None) {
        LogWarning("已启动，关闭后才可调用");
        return;
    }
    if (!ParseEndpoint()) return;
    Init();
    networkMode = NetworkMode::Host;

    auto client = std::make_shared<LocalClient>();
    EnsInstance::Client = client;
    auto host = std::make_shared<EnsHost>(client);
    EnsInstance::Host = host;

    EnsInstance::Server = std::make_shared<EnsServer>(IP, Port);
    EnsInstance::Server->ClientConnections[host->ClientId] = host;
    EnsInstance::OnServerConnect.Invoke();
}

void EnsEntry::SetServerListening(bool listening) {
    if (!EnsInstance::Server) {
        LogError("未启动服务器");
        return;
    }
    if (listening) EnsInstance::Server->StartListening();
    else EnsInstance::Server->EndListening();
}

void EnsEntry::ShutDown() {
    if (networkMode == NetworkMode::None) return;

    if (networkMode == NetworkMode::Server) {
        try {
            if (EnsInstance::Server) EnsInstance::Server->ShutDown();
        } catch (const std::exception& e) {
            LogCaught(e);
        }
        EnsInstance::Server.reset();
        networkMode = NetworkMode::None;
        return;
    }

    try {
        if (networkMode == NetworkMode::Client) {
            if (EnsInstance::Client) EnsInstance::Client->ShutDown();
        } else if (networkMode == NetworkMode::Host) {
            if (EnsInstance::Server) {
                try {
                    EnsInstance::Server->ShutDown();
                } catch (const std::exception& e) {
                    LogCaught(e);
                }
            }
            if (EnsInstance::Client) {
                try {
                    EnsInstance::Client->ShutDown();
                } catch (const std::exception& e) {
                    LogCaught(e);
                }
            }
        }
    } catch (const std::exception& e) {
        LogCaught(e);
    }

    EnsInstance::Server.reset();
    EnsInstance::Client.reset();
    EnsInstance::Host.reset();
    networkMode = NetworkMode::None;

    if (EnsInstance::ClientConnectRejected) {
        EnsInstance::OnConnectionRejected.Invoke();
        EnsInstance::ClientConnectRejected = false;
    }
    if (!EnsInstance::RoomExitInvoke) EnsInstance::OnExitRoom.Invoke();
    if (!EnsInstance::ServerDisconnectInvoke) {
        EnsInstance::LocalClientId = -1;
        EnsInstance::OnServerDisconnect.Invoke();
    }
    EnsInstance::PresentRoomId = 0;
    EnsInstance::ServerTimeMs = 0;
}

void EnsEntry::SendRoomMessage(uint8_t type, bool hasParam, int32_t param) {
    if (!EnsInstance::Client) {
        LogError("当前状态不能发送房间消息");
        return;
    }
    MsgR_CS body;
    body.type = type;
    body.hasParam = hasParam;
    body.param = param;
    EnsInstance::Client->Send(Delivery::Reliable, body);
}

void EnsEntry::CreateRoom() { SendRoomMessage(0, false, 0); }
void EnsEntry::ExitRoom() { SendRoomMessage(1, false, 0); }
void EnsEntry::JoinRoom(int32_t roomId) { SendRoomMessage(2, true, roomId); }

}  // namespace ens
