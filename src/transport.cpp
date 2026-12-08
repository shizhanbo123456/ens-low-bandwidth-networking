#include "ens/transport.hpp"

#include <cstring>

#include "ens/log.hpp"

namespace ens {

namespace {

std::atomic<int> g_protocolId{0};
std::atomic<int> g_listenerId{0};
std::once_flag g_platformOnce;

void CloseSocket(ens_socket_t s) {
    if (s == kInvalidSocket) return;
#if defined(_WIN32)
    ::closesocket(s);
#else
    ::close(s);
#endif
}

uint64_t EndpointKey(const sockaddr_in& addr) {
    return (static_cast<uint64_t>(addr.sin_addr.s_addr) << 16) | static_cast<uint64_t>(addr.sin_port);
}

bool MakeSockAddr(const std::string& ip, int port, sockaddr_in& out) {
    std::memset(&out, 0, sizeof(out));
    out.sin_family = AF_INET;
    out.sin_port = htons(static_cast<uint16_t>(port));
    if (ip.empty() || ip == "0.0.0.0" || ip == "any") {
        out.sin_addr.s_addr = htonl(INADDR_ANY);
        return true;
    }
    if (ip == "255.255.255.255") {
        out.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        return true;
    }
#if defined(_WIN32)
    return ::inet_pton(AF_INET, ip.c_str(), &out.sin_addr) == 1;
#else
    return ::inet_pton(AF_INET, ip.c_str(), &out.sin_addr) == 1;
#endif
}

}  // namespace

std::function<std::shared_ptr<ProtocolBase>(const std::string&, int)> ProtocolFactory::clientFactory;
std::function<std::shared_ptr<ListenerBase>(const std::string&, int)> ProtocolFactory::listenerFactory;
ConcurrentType ProtocolFactory::mode = ConcurrentType::Multithreading;
std::function<void(std::shared_ptr<ProtocolBase>)> ProtocolFactory::onRecvConnection;

void PlatformInit() {
    std::call_once(g_platformOnce, []() {
#if defined(_WIN32)
        WSADATA data;
        if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) LogError("WSAStartup 失败");
#endif
        // 默认走 UDP，与 C# 一致
        if (!ProtocolFactory::clientFactory) ProtocolFactory::clientFactory = MakeUdpClient;
        if (!ProtocolFactory::listenerFactory) ProtocolFactory::listenerFactory = MakeUdpListener;
    });
}

std::shared_ptr<ProtocolBase> ProtocolFactory::GetClient(const std::string& ip, int port) {
    PlatformInit();
    try {
        return clientFactory ? clientFactory(ip, port) : MakeUdpClient(ip, port);
    } catch (const std::exception& e) {
        LogCaught(e);
        return nullptr;
    }
}

std::shared_ptr<ListenerBase> ProtocolFactory::GetListener(const std::string& ip, int port) {
    PlatformInit();
    try {
        return listenerFactory ? listenerFactory(ip, port) : MakeUdpListener(ip, port);
    } catch (const std::exception& e) {
        LogCaught(e);
        return nullptr;
    }
}

int ListenerBase::NextId() { return g_listenerId++; }

// ---------------- ProtocolBase ----------------
ProtocolBase::ProtocolBase() : sendBuffer([this](uint8_t* b, int n) { Send(b, n); }) {}

ProtocolBase::~ProtocolBase() = default;

void ProtocolBase::Init(const std::string& ip, int port) {
    IP = ip;
    Port = port;
    Id = g_protocolId++;
}

void ProtocolBase::ShutDown() { Cancelled.store(true); }

bool ProtocolBase::TryEnqueueReceive(Bytes&& data) {
    if (Cancelled.load()) return false;
    if (receiveCount_.load() >= kReceiveBufferSoftLimit) {
        if (!overflowLogged_.exchange(true))
            LogWarning("[W]接收缓冲积压超过 " + std::to_string(kReceiveBufferSoftLimit) + " 包，开始丢弃新包");
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        receiveQueue_.push_back(std::move(data));
    }
    receiveCount_.fetch_add(1);
    overflowLogged_.store(false);
    return true;
}

bool ProtocolBase::TryDequeueReceive(Bytes& out) {
    std::lock_guard<std::mutex> lock(queueMutex_);
    if (receiveQueue_.empty()) return false;
    out = std::move(receiveQueue_.front());
    receiveQueue_.pop_front();
    receiveCount_.fetch_sub(1);
    return true;
}

// ---------------- UDP 客户端 / 服务端侧连接 ----------------
UdpProtocol::UdpProtocol(const std::string& ip, int port, bool serverSide, ens_socket_t shared,
                         const sockaddr_in* remote) {
    PlatformInit();
    if (shared != kInvalidSocket) {
        socket_ = shared;
        ownsSocket_ = false;
    } else {
        socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == kInvalidSocket) throw ProtocolError("UDP socket 创建失败");
    }

    Init(ip, port);

    if (remote) {
        remote_ = *remote;
        hasRemote_ = true;
    } else if (!serverSide) {
        if (!MakeSockAddr(ip, port, remote_)) throw ProtocolError("UDP 目标地址非法：" + ip);
        hasRemote_ = true;
        // connect 后可用 send/recv，且只收该对端数据
        ::connect(socket_, reinterpret_cast<sockaddr*>(&remote_), sizeof(remote_));
        sockaddr_in local{};
        socklen_t len = sizeof(local);
        ::getsockname(socket_, reinterpret_cast<sockaddr*>(&local), &len);
        Port = ntohs(local.sin_port);
    }

    Initialized = true;
    thread_ = std::thread([this]() { ReceiveLoop(); });
}

UdpProtocol::~UdpProtocol() {
    ShutDown();
    if (thread_.joinable()) thread_.join();
    if (ownsSocket_) CloseSocket(socket_);
    socket_ = kInvalidSocket;
}

void UdpProtocol::Send(uint8_t* bytes, int length) {
    if (socket_ == kInvalidSocket || !hasRemote_) return;
    ::sendto(socket_, reinterpret_cast<const char*>(bytes), length, 0,
             reinterpret_cast<const sockaddr*>(&remote_), sizeof(remote_));
}

void UdpProtocol::ShutDown() {
    if (Cancelled.exchange(true)) return;
    if (ownsSocket_ && socket_ != kInvalidSocket) {
        CloseSocket(socket_);
        socket_ = kInvalidSocket;
    }
}

void UdpProtocol::ReceiveLoop() {
    std::vector<uint8_t> buf(kMaxFrameLength + 64);
    while (!Cancelled.load()) {
        sockaddr_in from{};
        socklen_t fromLen = sizeof(from);
#if defined(_WIN32)
        int n = ::recvfrom(socket_, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0,
                           reinterpret_cast<sockaddr*>(&from), &fromLen);
#else
        int n = static_cast<int>(::recvfrom(socket_, buf.data(), buf.size(), 0,
                                           reinterpret_cast<sockaddr*>(&from), &fromLen));
#endif
        if (n <= 0) {
            if (Cancelled.load()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        Bytes data(buf.begin(), buf.begin() + n);
        TryEnqueueReceive(std::move(data));
    }
}

// ---------------- UDP 监听器 ----------------
UdpListener::UdpListener(const std::string& ip, int port) : ListenerBase(ip.empty() ? "0.0.0.0" : ip, port) {
    PlatformInit();
    socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_ == kInvalidSocket) throw ProtocolError("UDP 监听 socket 创建失败");
    sockaddr_in addr{};
    if (!MakeSockAddr(IP_, Port_, addr)) throw ProtocolError("UDP 监听地址非法：" + IP_);
    if (::bind(socket_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        CloseSocket(socket_);
        socket_ = kInvalidSocket;
        throw ProtocolError("UDP 端口绑定失败：" + std::to_string(Port_));
    }
}

UdpListener::~UdpListener() {
    ShutDown();
    if (thread_.joinable()) thread_.join();
}

void UdpListener::StartListening() {
    if (Listening) return;
    Listening = true;
    if (!thread_.joinable()) thread_ = std::thread([this]() { ReceiveLoop(); });
}

void UdpListener::EndListening() { Listening = false; }

void UdpListener::ReceiveLoop() {
    std::vector<uint8_t> buf(kMaxFrameLength + 64);
    while (!Cancelled.load()) {
        sockaddr_in from{};
        socklen_t fromLen = sizeof(from);
#if defined(_WIN32)
        int n = ::recvfrom(socket_, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0,
                           reinterpret_cast<sockaddr*>(&from), &fromLen);
#else
        int n = static_cast<int>(::recvfrom(socket_, buf.data(), buf.size(), 0,
                                           reinterpret_cast<sockaddr*>(&from), &fromLen));
#endif
        if (n <= 0) {
            if (Cancelled.load()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (!Listening) continue;
        Bytes data(buf.begin(), buf.begin() + n);
        std::lock_guard<std::mutex> lock(pendingMutex_);
        pending_.emplace_back(std::move(data), from);
    }
}

void UdpListener::Update() {
    std::deque<std::pair<Bytes, sockaddr_in>> batch;
    {
        std::lock_guard<std::mutex> lock(pendingMutex_);
        batch.swap(pending_);
    }
    for (auto& item : batch) {
        if (!Listening || Cancelled.load()) continue;
        uint64_t key = EndpointKey(item.second);
        auto it = connections_.find(key);
        if (it == connections_.end()) {
            auto conn = std::make_shared<UdpProtocol>(IP_, Port_, true, socket_, &item.second);
            connections_[key] = conn;
            if (ProtocolFactory::onRecvConnection) ProtocolFactory::onRecvConnection(conn);
            conn->TryEnqueueReceive(std::move(item.first));
        } else {
            it->second->TryEnqueueReceive(std::move(item.first));
        }
    }
}

void UdpListener::ShutDown() {
    if (Cancelled.exchange(true)) return;
    Listening = false;
    CloseSocket(socket_);
    socket_ = kInvalidSocket;
    std::lock_guard<std::mutex> lock(pendingMutex_);
    pending_.clear();
    for (auto& kv : connections_) kv.second->ShutDown();
    connections_.clear();
}

// ---------------- TCP ----------------
namespace {

// 找到第一个「连续 >=3 个分隔符」的结束位置（含），返回 false 表示还没有完整帧
bool FindFrameEnd(const Bytes& pending, size_t& endPos) {
    for (size_t i = 0; i < pending.size(); ++i) {
        if (pending[i] != kSeparator) continue;
        size_t run = 1;
        while (i + run < pending.size() && pending[i + run] == kSeparator) ++run;
        if (run >= 3) {
            endPos = i + run;
            return true;
        }
        if (run < 3) i += run - 1;
    }
    return false;
}

}  // namespace

TcpProtocol::TcpProtocol(ens_socket_t socket) : socket_(socket) {
    PlatformInit();
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    ::getpeername(socket_, reinterpret_cast<sockaddr*>(&peer), &len);
    char ipbuf[64] = {0};
    ::inet_ntop(AF_INET, &peer.sin_addr, ipbuf, sizeof(ipbuf));
    Init(ipbuf, ntohs(peer.sin_port));
    Initialized = true;
    thread_ = std::thread([this]() { ReceiveLoop(); });
}

TcpProtocol::~TcpProtocol() {
    ShutDown();
    if (thread_.joinable()) thread_.join();
    CloseSocket(socket_);
    socket_ = kInvalidSocket;
}

void TcpProtocol::Send(uint8_t* bytes, int length) {
    if (socket_ == kInvalidSocket) return;
    std::lock_guard<std::mutex> lock(sendMutex_);
    int sent = 0;
    while (sent < length) {
#if defined(_WIN32)
        int n = ::send(socket_, reinterpret_cast<const char*>(bytes) + sent, length - sent, 0);
#else
        int n = static_cast<int>(::send(socket_, bytes + sent, static_cast<size_t>(length - sent), 0));
#endif
        if (n <= 0) return;
        sent += n;
    }
}

void TcpProtocol::ShutDown() {
    if (Cancelled.exchange(true)) return;
    if (socket_ != kInvalidSocket) {
        CloseSocket(socket_);
        socket_ = kInvalidSocket;
    }
}

void TcpProtocol::ReceiveLoop() {
    std::vector<uint8_t> buf(4096);
    while (!Cancelled.load()) {
#if defined(_WIN32)
        int n = ::recv(socket_, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0);
#else
        int n = static_cast<int>(::recv(socket_, buf.data(), buf.size(), 0));
#endif
        if (n <= 0) {
            MarkTransportClosed();
            return;
        }
        pending_.insert(pending_.end(), buf.begin(), buf.begin() + n);

        // 只切出完整帧区间投递，半包留在 pending_
        size_t endPos = 0;
        while (FindFrameEnd(pending_, endPos)) {
            Bytes chunk(pending_.begin(), pending_.begin() + static_cast<long>(endPos));
            pending_.erase(pending_.begin(), pending_.begin() + static_cast<long>(endPos));
            TryEnqueueReceive(std::move(chunk));
        }
        if (pending_.size() > static_cast<size_t>(kMaxFrameLength) * 4) pending_.clear();  // 防脏数据堆积
    }
}

TcpListener::TcpListener(const std::string& ip, int port) : ListenerBase(ip.empty() ? "0.0.0.0" : ip, port) {
    PlatformInit();
    socket_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_ == kInvalidSocket) throw ProtocolError("TCP 监听 socket 创建失败");
    int reuse = 1;
    ::setsockopt(socket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in addr{};
    if (!MakeSockAddr(IP_, Port_, addr)) throw ProtocolError("TCP 监听地址非法：" + IP_);
    if (::bind(socket_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        CloseSocket(socket_);
        socket_ = kInvalidSocket;
        throw ProtocolError("TCP 端口绑定失败：" + std::to_string(Port_));
    }
}

TcpListener::~TcpListener() {
    ShutDown();
    if (thread_.joinable()) thread_.join();
}

void TcpListener::StartListening() {
    if (Listening) return;
    if (::listen(socket_, SOMAXCONN) != 0) throw ProtocolError("TCP listen 失败");
    Listening = true;
    if (!thread_.joinable()) thread_ = std::thread([this]() { AcceptLoop(); });
}

void TcpListener::EndListening() {
    Listening = false;
    if (socket_ != kInvalidSocket) {
        CloseSocket(socket_);
        socket_ = kInvalidSocket;
    }
}

void TcpListener::AcceptLoop() {
    while (!Cancelled.load() && Listening) {
        sockaddr_in peer{};
        socklen_t len = sizeof(peer);
        ens_socket_t client = ::accept(socket_, reinterpret_cast<sockaddr*>(&peer), &len);
        if (client == kInvalidSocket) {
            if (Cancelled.load() || !Listening) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        auto proto = std::make_shared<TcpProtocol>(client);
        std::lock_guard<std::mutex> lock(pendingMutex_);
        pending_.push_back(proto);
    }
}

void TcpListener::Update() {
    std::deque<std::shared_ptr<ProtocolBase>> batch;
    {
        std::lock_guard<std::mutex> lock(pendingMutex_);
        batch.swap(pending_);
    }
    for (auto& conn : batch) {
        if (Cancelled.load()) {
            conn->ShutDown();
            continue;
        }
        if (ProtocolFactory::onRecvConnection) ProtocolFactory::onRecvConnection(conn);
    }
}

void TcpListener::ShutDown() {
    if (Cancelled.exchange(true)) return;
    Listening = false;
    CloseSocket(socket_);
    socket_ = kInvalidSocket;
    std::lock_guard<std::mutex> lock(pendingMutex_);
    for (auto& c : connections_) c->ShutDown();
    connections_.clear();
}

// ---------------- 工厂 ----------------
std::shared_ptr<ProtocolBase> MakeUdpClient(const std::string& ip, int port) {
    return std::make_shared<UdpProtocol>(ip, port, false);
}
std::shared_ptr<ListenerBase> MakeUdpListener(const std::string& ip, int port) {
    return std::make_shared<UdpListener>(ip, port);
}
std::shared_ptr<ProtocolBase> MakeTcpClient(const std::string& ip, int port) {
    PlatformInit();
    ens_socket_t s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalidSocket) throw ProtocolError("TCP socket 创建失败");
    sockaddr_in addr{};
    if (!MakeSockAddr(ip, port, addr)) throw ProtocolError("TCP 目标地址非法：" + ip);
    if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        CloseSocket(s);
        throw ProtocolError("TCP 连接失败：" + ip + ":" + std::to_string(port));
    }
    return std::make_shared<TcpProtocol>(s);
}
std::shared_ptr<ListenerBase> MakeTcpListener(const std::string& ip, int port) {
    return std::make_shared<TcpListener>(ip, port);
}

}  // namespace ens
