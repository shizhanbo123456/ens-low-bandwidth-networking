// 传输抽象：ProtocolBase（一条连接）/ ListenerBase（监听器）/ 工厂
// 默认 UDP，与 C# Protocol 一致；可切换 TCP
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ens/buffer.hpp"
#include "ens/frame.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using ens_socket_t = SOCKET;
constexpr ens_socket_t kInvalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using ens_socket_t = int;
constexpr ens_socket_t kInvalidSocket = -1;
#endif

namespace ens {

// 传输并发模式：对齐 C# Protocol.ConcurrentType（Asynchronous 在 C++ 侧同样用线程实现）
enum class ConcurrentType { Multithreading, Asynchronous };

class ProtocolBase;

class ListenerBase;

struct ProtocolFactory {
    // 默认 UDP
    static std::function<std::shared_ptr<ProtocolBase>(const std::string&, int)> clientFactory;
    static std::function<std::shared_ptr<ListenerBase>(const std::string&, int)> listenerFactory;
    static ConcurrentType mode;
    static std::function<void(std::shared_ptr<ProtocolBase>)> onRecvConnection;

    static std::shared_ptr<ProtocolBase> GetClient(const std::string& ip, int port);
    static std::shared_ptr<ListenerBase> GetListener(const std::string& ip, int port);
};

class ProtocolBase {
public:
    ProtocolBase();
    virtual ~ProtocolBase();

    // 直接发送裸字节（SendBuffer 的回调出口）
    virtual void Send(uint8_t* bytes, int length) = 0;
    virtual void ShutDown();

    bool TryEnqueueReceive(Bytes&& data);
    bool TryDequeueReceive(Bytes& out);

    std::string IP;
    int Port = 0;
    int Id = 0;
    SendBuffer sendBuffer;
    bool Initialized = false;
    std::atomic<bool> Cancelled{false};
    std::atomic<bool> TransportClosed{false};

    static constexpr int kReceiveBufferSoftLimit = 512;

protected:
    void Init(const std::string& ip, int port);
    void MarkTransportClosed() { TransportClosed.store(true); }

    std::mutex queueMutex_;
    std::deque<Bytes> receiveQueue_;
    std::atomic<int> receiveCount_{0};
    std::atomic<bool> overflowLogged_{false};
};

class ListenerBase {
public:
    ListenerBase(const std::string& ip, int port) : IP_(ip), Port_(port), Id_(NextId()) {}
    virtual ~ListenerBase() = default;

    virtual void StartListening() = 0;
    virtual void EndListening() = 0;
    virtual void Update() {}
    virtual void ShutDown() {
        Listening = false;
        Cancelled = true;
    }

    bool Listening = false;
    std::atomic<bool> Cancelled{false};
    int Id = 0;

protected:
    static int NextId();
    std::string IP_;
    int Port_ = 0;
    int Id_ = 0;
};

// ---------------- UDP ----------------
class UdpProtocol : public ProtocolBase {
public:
    UdpProtocol(const std::string& ip, int port, bool serverSide, ens_socket_t shared = kInvalidSocket,
                const sockaddr_in* remote = nullptr);
    ~UdpProtocol() override;

    void Send(uint8_t* bytes, int length) override;
    void ShutDown() override;

private:
    void ReceiveLoop();

    ens_socket_t socket_ = kInvalidSocket;
    bool ownsSocket_ = true;
    sockaddr_in remote_{};
    bool hasRemote_ = false;
    std::thread thread_;
};

class UdpListener : public ListenerBase {
public:
    UdpListener(const std::string& ip, int port);
    ~UdpListener() override;

    void StartListening() override;
    void EndListening() override;
    void Update() override;
    void ShutDown() override;

private:
    void ReceiveLoop();

    ens_socket_t socket_ = kInvalidSocket;
    std::thread thread_;
    std::mutex pendingMutex_;
    std::deque<std::pair<Bytes, sockaddr_in>> pending_;
    std::unordered_map<uint64_t, std::shared_ptr<UdpProtocol>> connections_;
};

// ---------------- TCP ----------------
class TcpProtocol : public ProtocolBase {
public:
    explicit TcpProtocol(ens_socket_t socket);
    ~TcpProtocol() override;

    void Send(uint8_t* bytes, int length) override;
    void ShutDown() override;

private:
    void ReceiveLoop();

    ens_socket_t socket_ = kInvalidSocket;
    std::thread thread_;
    std::mutex sendMutex_;
    Bytes pending_;  // 粘包/半包累积
};

class TcpListener : public ListenerBase {
public:
    TcpListener(const std::string& ip, int port);
    ~TcpListener() override;

    void StartListening() override;
    void EndListening() override;
    void Update() override;
    void ShutDown() override;

private:
    void AcceptLoop();

    ens_socket_t socket_ = kInvalidSocket;
    std::thread thread_;
    std::mutex pendingMutex_;
    std::deque<std::shared_ptr<ProtocolBase>> pending_;
    std::vector<std::shared_ptr<TcpProtocol>> connections_;
};

// 工厂出口（对齐 C# TransportUdp / TransportTcp）
std::shared_ptr<ProtocolBase> MakeUdpClient(const std::string& ip, int port);
std::shared_ptr<ListenerBase> MakeUdpListener(const std::string& ip, int port);
std::shared_ptr<ProtocolBase> MakeTcpClient(const std::string& ip, int port);
std::shared_ptr<ListenerBase> MakeTcpListener(const std::string& ip, int port);

// 平台初始化（Winsock 等）
void PlatformInit();

}  // namespace ens
