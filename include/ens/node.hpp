// 收发主体：DataTransportBase（连接/客户端共用）与服务器/客户端/Host
#pragma once

#include <memory>

#include "ens/buffer.hpp"
#include "ens/delivery.hpp"
#include "ens/frame.hpp"
#include "ens/key_library.hpp"
#include "ens/proto.hpp"
#include "ens/transport.hpp"

namespace ens {

class EnsRoom;

class DataTransportBase {
public:
    virtual ~DataTransportBase() = default;

    // 发送一个协议体：写入当前发送缓冲，按需登记重传
    // 长度超限时回滚 indexStart，避免错误数据被发出
    template <class Body>
    void Send(Delivery delivery, Body body) {
        SendBuffer* sb = GetSendBuffer();
        if (!sb) return;
        uint16_t deliveryId = deliverySource.DeliveryToId(delivery);
        body.delivery = deliveryId;
        int bodyLength = BodyLength(body);
        if (bodyLength > kMaxFrameBodyLength) {
            LogError("帧长度超限：" + std::to_string(bodyLength) + " > " +
                     std::to_string(kMaxFrameBodyLength) + "，已丢弃");
            return;
        }
        sb->RequireLength(bodyLength + 8);
        int bytesStart = sb->indexStart;
        int written = 0;
        try {
            ByteWriter w(sb->data(), sb->capacity(), bytesStart);
            body.Write(w);
            written = w.index() - bytesStart;
        } catch (const std::exception& e) {
            sb->indexStart = bytesStart;  // 回滚：半截字节不能留在缓冲里
            LogCaught(e);
            return;
        }
        if (written > kMaxFrameBodyLength) {
            sb->indexStart = bytesStart;
            LogError("帧长度超限（实际写入 " + std::to_string(written) + " > " +
                     std::to_string(kMaxFrameBodyLength) + "），已丢弃");
            return;
        }
        sb->indexStart = bytesStart + written;
        sb->data()[sb->indexStart++] = LengthToByte(written);
        sb->AddSeparator();

        if (keyLibrary && delivery != Delivery::Unreliable) {
            keyLibrary->Track(delivery, deliveryId, sb->data()[bytesStart], sb->data(), bytesStart, written);
        }
    }

    virtual void Update() = 0;
    virtual void FlushSendBuffer() = 0;
    virtual void ShutDown() {}
    virtual std::shared_ptr<ProtocolBase> GetProtocolBase() { return nullptr; }

    int64_t hbRecvTime = 0;
    int64_t hbSendTime = 0;
    DeliverySource deliverySource;
    std::unique_ptr<KeyLibrary> keyLibrary;

protected:
    virtual SendBuffer* GetSendBuffer() { return nullptr; }
};

// 服务器侧的一条客户端连接
class EnsConnection : public DataTransportBase, public std::enable_shared_from_this<EnsConnection> {
public:
    EnsConnection(std::shared_ptr<ProtocolBase> proto, int16_t clientId,
                  std::function<void(EnsConnection*)> onShutDown);
    ~EnsConnection() override;

    void Update() override;
    void FlushSendBuffer() override;
    void ShutDown() override;
    std::shared_ptr<ProtocolBase> GetProtocolBase() override { return connection_; }

    int16_t ClientId = 0;
    EnsRoom* room = nullptr;

protected:
    // Host 模式走进程内回环，不经 ProtocolBase，使用此默认构造
    EnsConnection() = default;
    SendBuffer* GetSendBuffer() override;

    bool on_ = true;
    bool shutdownStarted_ = false;

private:
    std::shared_ptr<ProtocolBase> connection_;
    std::function<void(EnsConnection*)> onShutDown_;
};

class EnsServer {
public:
    EnsServer(const std::string& ip, int port);
    ~EnsServer();

    void StartListening();
    void EndListening();
    void Update();
    void FlushSendBuffer();
    void ShutDown();

    std::unordered_map<int16_t, std::shared_ptr<EnsConnection>> ClientConnections;
    std::shared_ptr<class EnsRoomManager> RoomManager;
    std::shared_ptr<ListenerBase> Listener;
    bool On = true;

private:
    void OnRecvConnectionInternal(std::shared_ptr<ProtocolBase> proto);
    void AcceptPendingConnections();
    void OnConnectionShutDown(EnsConnection* conn);

    std::vector<int16_t> toRemove_;
    std::mutex pendingMutex_;
    std::deque<std::shared_ptr<ProtocolBase>> pendingConnections_;
    int16_t connectionIndex_ = 0;
};

class EnsClient : public DataTransportBase {
public:
    explicit EnsClient(std::shared_ptr<ProtocolBase> proto);
    ~EnsClient() override;

    void Update() override;
    void FlushSendBuffer() override;
    void ShutDown() override;
    std::shared_ptr<ProtocolBase> GetProtocolBase() override { return client_; }

protected:
    EnsClient() = default;
    void EnsureInitialized();
    void SendHeartbeat();
    SendBuffer* GetSendBuffer() override;

    std::shared_ptr<ProtocolBase> client_;
    bool on_ = true;
    bool shutdownStarted_ = false;
};

// Host 模式：进程内回环，无需真实 socket
class LocalClient : public EnsClient {
public:
    LocalClient();
    ~LocalClient() override;

    void Update() override;
    void FlushSendBuffer() override;
    void ShutDown() override;

    std::deque<Bytes> ReceivedData;

protected:
    SendBuffer* GetSendBuffer() override;

private:
    SendBuffer* buffer_ = nullptr;
    bool shutdownStarted_ = false;
};

class EnsHost : public EnsConnection {
public:
    explicit EnsHost(std::shared_ptr<LocalClient> client);
    ~EnsHost() override;

    void Update() override;
    void FlushSendBuffer() override;
    void ShutDown() override;

    std::deque<Bytes> ReceivedData;

protected:
    SendBuffer* GetSendBuffer() override;

private:
    std::shared_ptr<LocalClient> client_;
    SendBuffer* buffer_ = nullptr;
    bool shutdownStarted_ = false;
};

}  // namespace ens
