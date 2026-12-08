#include "ens/node.hpp"

#include "ens/entry.hpp"
#include "ens/instance.hpp"
#include "ens/log.hpp"
#include "ens/time.hpp"

namespace ens {

// ---------------- EnsConnection ----------------
EnsConnection::EnsConnection(std::shared_ptr<ProtocolBase> proto, int16_t clientId,
                             std::function<void(EnsConnection*)> onShutDown)
    : connection_(std::move(proto)), onShutDown_(std::move(onShutDown)), ClientId(clientId) {
    hbRecvTime = time::timeMs() + EnsInstance::DisconnectThreshold;
    hbSendTime = time::timeMs() + EnsInstance::HeartbeatMsgInterval;
    if (connection_) {
        keyLibrary = std::make_unique<KeyLibrary>(&connection_->sendBuffer, &deliverySource);
        MsgC_SC body;
        body.clientId = ClientId;
        Send(Delivery::Reliable, body);
    }
}

EnsConnection::~EnsConnection() = default;

SendBuffer* EnsConnection::GetSendBuffer() {
    if (!on_ || !keyLibrary || !connection_) return nullptr;
    return &connection_->sendBuffer;
}

void EnsConnection::Update() {
    if (!connection_) return;
    if (connection_->TransportClosed.load()) {
        ShutDown();
        return;
    }
    Bytes data;
    while (on_ && connection_->TryDequeueReceive(data)) {
        std::vector<Segment> segments = ExtractData(data.data(), static_cast<int>(data.size()));
        for (const Segment& part : segments) {
            try {
                bool skip = false;
                if (keyLibrary) keyLibrary->OnRecvData(data.data(), part, skip);
                if (skip) continue;
                MessageHandlerServer::Invoke(this, data.data(), part);
            } catch (const std::exception& e) {
                LogCaught(e);
            }
            if (!on_) break;
        }
    }
    if (on_ && keyLibrary) keyLibrary->Update();
}

void EnsConnection::FlushSendBuffer() {
    if (connection_) connection_->sendBuffer.Flush();
}

void EnsConnection::ShutDown() {
    if (shutdownStarted_) return;
    shutdownStarted_ = true;
    on_ = false;

    auto connection = connection_;
    if (room != nullptr) {
        try {
            room->Exit(shared_from_this());
        } catch (const std::exception& e) {
            LogCaught(e);
        }
        room = nullptr;
    }
    if (onShutDown_) onShutDown_(this);

    try {
        if (connection && connection->Initialized && !connection->Cancelled.load()) {
            // on_ 已关闭，绕开 GetSendBuffer 直接写最后一帧断开通知
            MsgD body;
            SendFrame(connection->sendBuffer, deliverySource.DeliveryToId(Delivery::Unreliable), body);
            connection->sendBuffer.Flush();
        }
    } catch (const std::exception& e) {
        LogCaught(e);
    }

    if (keyLibrary) {
        keyLibrary->Clear();
        keyLibrary.reset();
    }
    if (connection) {
        connection->ShutDown();
    }
    connection_.reset();
    room = nullptr;
}

// ---------------- EnsServer ----------------
EnsServer::EnsServer(const std::string& ip, int port) {
    Listener = ProtocolFactory::GetListener(ip, port);
    RoomManager = std::make_shared<EnsRoomManager>();
    On = true;

    ProtocolFactory::onRecvConnection = [this](std::shared_ptr<ProtocolBase> conn) {
        if (!conn) return;
        std::lock_guard<std::mutex> lock(pendingMutex_);
        pendingConnections_.push_back(std::move(conn));
    };
}

EnsServer::~EnsServer() { ShutDown(); }

void EnsServer::OnRecvConnectionInternal(std::shared_ptr<ProtocolBase> proto) {
    do {
        ++connectionIndex_;
        if (connectionIndex_ == INT16_MAX) connectionIndex_ = 0;
    } while (ClientConnections.find(connectionIndex_) != ClientConnections.end());

    int16_t index = connectionIndex_;
    auto connection = std::make_shared<EnsConnection>(std::move(proto), index,
                                                     [this](EnsConnection* c) { OnConnectionShutDown(c); });
    ClientConnections[index] = connection;
}

void EnsServer::AcceptPendingConnections() {
    std::deque<std::shared_ptr<ProtocolBase>> batch;
    {
        std::lock_guard<std::mutex> lock(pendingMutex_);
        batch.swap(pendingConnections_);
    }
    for (auto& conn : batch) {
        if (!On) {
            conn->ShutDown();
            continue;
        }
        OnRecvConnectionInternal(std::move(conn));
    }
}

void EnsServer::OnConnectionShutDown(EnsConnection* conn) {
    if (!On || conn == nullptr) return;
    if (conn->room != nullptr) conn->room->Exit(ClientConnections[conn->ClientId]);
    toRemove_.push_back(conn->ClientId);
}

void EnsServer::StartListening() {
    if (!On || !Listener) {
        LogError("服务器未启动，无法开始监听");
        return;
    }
    if (!Listener->Listening) Listener->StartListening();
}

void EnsServer::EndListening() {
    if (!On || !Listener) return;
    if (Listener->Listening) Listener->EndListening();
}

void EnsServer::Update() {
    if (!On) return;
    if (Listener) Listener->Update();
    AcceptPendingConnections();
    if (RoomManager) {
        RoomManager->Update();
        for (auto& kv : RoomManager->rooms) kv.second->Update();
    }

    for (auto& kv : ClientConnections) {
        auto& conn = kv.second;
        if (time::timeMs() > conn->hbRecvTime) {
            toRemove_.push_back(kv.first);
            continue;
        }
        conn->Update();
    }

    if (!toRemove_.empty()) {
        for (int16_t id : toRemove_) {
            auto it = ClientConnections.find(id);
            if (it == ClientConnections.end()) continue;
            it->second->ShutDown();
            ClientConnections.erase(it);
        }
        toRemove_.clear();
    }
}

void EnsServer::FlushSendBuffer() {
    if (!On) return;
    for (auto& kv : ClientConnections) kv.second->FlushSendBuffer();
}

void EnsServer::ShutDown() {
    if (!On) return;
    On = false;
    EndListening();
    if (Listener) {
        Listener->ShutDown();
        Listener.reset();
    }
    ProtocolFactory::onRecvConnection = nullptr;
    AcceptPendingConnections();
    if (RoomManager) {
        RoomManager->ShutDown();
        RoomManager.reset();
    }
    for (auto& kv : ClientConnections) kv.second->ShutDown();
    ClientConnections.clear();
    toRemove_.clear();
}

// ---------------- EnsClient ----------------
EnsClient::EnsClient(std::shared_ptr<ProtocolBase> proto) : client_(std::move(proto)) {
    hbRecvTime = time::timeMs() + EnsInstance::DisconnectThreshold;
    hbSendTime = time::timeMs() + EnsInstance::HeartbeatMsgInterval;
    if (!client_) throw ProtocolError("客户端传输创建失败");
    on_ = true;
    EnsureInitialized();
}

EnsClient::~EnsClient() = default;

void EnsClient::EnsureInitialized() {
    if (!keyLibrary && client_ && client_->Initialized)
        keyLibrary = std::make_unique<KeyLibrary>(&client_->sendBuffer, &deliverySource);
}

SendBuffer* EnsClient::GetSendBuffer() {
    EnsureInitialized();
    if (!client_ || !client_->Initialized || !keyLibrary) {
        LogWarning("客户端初始化中");
        return nullptr;
    }
    return &client_->sendBuffer;
}

void EnsClient::SendHeartbeat() {
    hbSendTime = time::timeMs() + EnsInstance::HeartbeatMsgInterval;
    MsgH_CS body;
    body.clientMillisecond = static_cast<int32_t>(static_cast<uint32_t>(time::NowMs()));
    Send(Delivery::Unreliable, body);
}

void EnsClient::Update() {
    if (!client_) return;
    if (client_->TransportClosed.load()) {
        EnsEntry::ShutDown();
        return;
    }
    EnsureInitialized();
    if (time::timeMs() > hbRecvTime) {
        EnsEntry::ShutDown();
        return;
    }
    if (time::timeMs() > hbSendTime) SendHeartbeat();
    if (!client_->Initialized || !keyLibrary) return;

    Bytes data;
    while (on_ && client_->TryDequeueReceive(data)) {
        std::vector<Segment> segments = ExtractData(data.data(), static_cast<int>(data.size()));
        for (const Segment& part : segments) {
            try {
                bool skip = false;
                keyLibrary->OnRecvData(data.data(), part, skip);
                if (skip) continue;
                MessageHandlerClient::Invoke(data.data(), part);
            } catch (const std::exception& e) {
                LogCaught(e);
            }
            if (!on_) break;
        }
    }
    if (on_) keyLibrary->Update();
}

void EnsClient::FlushSendBuffer() {
    if (!client_ || !client_->Initialized) return;
    client_->sendBuffer.Flush();
}

void EnsClient::ShutDown() {
    if (shutdownStarted_) return;
    shutdownStarted_ = true;
    on_ = false;

    auto client = client_;
    try {
        if (client && client->Initialized && !client->Cancelled.load()) {
            MsgD body;
            SendFrame(client->sendBuffer, deliverySource.DeliveryToId(Delivery::Unreliable), body);
            client->sendBuffer.Flush();
        }
    } catch (const std::exception& e) {
        LogCaught(e);
    }

    if (keyLibrary) {
        keyLibrary->Clear();
        keyLibrary.reset();
    }
    if (client) client->ShutDown();
    client_.reset();
}

// ---------------- LocalClient（Host 模式） ----------------
LocalClient::LocalClient() : EnsClient() {
    on_ = true;
    buffer_ = new SendBuffer([this](uint8_t* bytes, int length) {
        Bytes copy(bytes, bytes + length);
        if (EnsInstance::Host) EnsInstance::Host->ReceivedData.push_back(std::move(copy));
    });
    hbRecvTime = time::timeMs() + EnsInstance::DisconnectThreshold;
    hbSendTime = time::timeMs() + EnsInstance::HeartbeatMsgInterval;
}

LocalClient::~LocalClient() {
    delete buffer_;
    buffer_ = nullptr;
}

SendBuffer* LocalClient::GetSendBuffer() {
    if (!on_ || !buffer_) return nullptr;
    return buffer_;
}

void LocalClient::Update() {
    if (!on_) return;
    if (time::timeMs() > hbSendTime) SendHeartbeat();
    while (!ReceivedData.empty() && on_) {
        Bytes data = std::move(ReceivedData.front());
        ReceivedData.pop_front();
        std::vector<Segment> segments = ExtractData(data.data(), static_cast<int>(data.size()));
        for (const Segment& part : segments) {
            try {
                MessageHandlerClient::Invoke(data.data(), part);
            } catch (const std::exception& e) {
                LogCaught(e);
            }
            if (!on_) break;
        }
    }
}

void LocalClient::FlushSendBuffer() {
    if (on_ && buffer_) buffer_->Flush();
}

void LocalClient::ShutDown() {
    if (shutdownStarted_) return;
    shutdownStarted_ = true;
    on_ = false;
    ReceivedData.clear();
}

// ---------------- EnsHost ----------------
EnsHost::EnsHost(std::shared_ptr<LocalClient> client) : client_(std::move(client)) {
    ReceivedData.clear();
    buffer_ = new SendBuffer([this](uint8_t* bytes, int length) {
        if (!client_) return;
        Bytes copy(bytes, bytes + length);
        client_->ReceivedData.push_back(std::move(copy));
    });
    ClientId = 0;
    EnsInstance::LocalClientId = ClientId;
    on_ = true;
    hbRecvTime = time::timeMs() + EnsInstance::DisconnectThreshold;
    hbSendTime = time::timeMs() + EnsInstance::HeartbeatMsgInterval;
}

EnsHost::~EnsHost() {
    delete buffer_;
    buffer_ = nullptr;
}

SendBuffer* EnsHost::GetSendBuffer() {
    if (!on_ || !buffer_) return nullptr;
    return buffer_;
}

void EnsHost::Update() {
    if (!on_) return;
    while (!ReceivedData.empty() && on_) {
        Bytes data = std::move(ReceivedData.front());
        ReceivedData.pop_front();
        std::vector<Segment> segments = ExtractData(data.data(), static_cast<int>(data.size()));
        for (const Segment& part : segments) {
            try {
                MessageHandlerServer::Invoke(this, data.data(), part);
            } catch (const std::exception& e) {
                LogCaught(e);
            }
            if (!on_) break;
        }
    }
}

void EnsHost::FlushSendBuffer() {
    if (on_ && buffer_) buffer_->Flush();
}

void EnsHost::ShutDown() {
    if (shutdownStarted_) return;
    shutdownStarted_ = true;
    on_ = false;
    ReceivedData.clear();
}

}  // namespace ens
