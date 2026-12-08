// 局域网 UDP 广播发现实现（对应 C# ProtocolWrapper.Broadcast）
//
// 与 C# 的两处有意差异（其余逐行对齐）：
//   1. 接收 socket 设 SO_REUSEADDR —— C# 未设，同机只能有一个进程接收广播；
//      C++ 侧放开后 host/client 可同时跑在一台机器上做联调。
//   2. 子网广播地址：C# 只认 Wireless80211 网卡（手机热点场景），
//      C++ 侧先找无线网卡，找不到再退到任意 UP 的非环回 IPv4 网卡（有线/容器/服务器可用）。
//
// 单线程驱动：Update() 内完成发包、收包、清理，全部状态为文件级静态，
// 与 C# static class 一致，不额外加锁。请勿在多线程并发调用。
#include "ens/broadcast.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "ens/buffer.hpp"
#include "ens/config.hpp"
#include "ens/log.hpp"
#include "ens/time.hpp"
#include "ens/transport.hpp"  // 平台 socket 类型与 PlatformInit()
#include "ens/wire.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <iphlpapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ens {

// ---- 静态配置（对应 C# 同名字段）----
int Broadcast::Port = 9900;
int64_t Broadcast::BroadcastInterval = 1000;
int64_t Broadcast::CleanupExpiredMessagesInterval = 500;
int64_t Broadcast::MessageTimeout = 5000;

namespace {

ens_socket_t g_sender = kInvalidSocket;
ens_socket_t g_receiver = kInvalidSocket;
sockaddr_in g_broadcastAddr{};

// 发送内容：保持插入顺序（对齐 C# Dictionary 的枚举顺序）
std::vector<std::pair<std::string, std::string>> g_sendContent;

// 接收内容：header -> 去重后的消息列表
std::unordered_map<std::string, std::vector<ReceivedMessage>> g_recvContent;

ReachTime g_sendTimer;
ReachTime g_cleanTimer;

constexpr int kPacketSize = 1400;
uint8_t g_sendBytes[kPacketSize];
uint8_t g_recvBytes[kPacketSize];

void CloseSocket(ens_socket_t& s) {
    if (s == kInvalidSocket) return;
#if defined(_WIN32)
    ::closesocket(s);
#else
    ::close(s);
#endif
    s = kInvalidSocket;
}

bool SetNonBlocking(ens_socket_t s) {
#if defined(_WIN32)
    u_long mode = 1;
    return ::ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    int flags = ::fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

// 对应 C# Format.DictionaryToString(wrapAll:false, addboundary:true)
// 输出形如：{k1}:{v1},{k2}:{v2}
std::string DictionaryToString(const std::vector<std::pair<std::string, std::string>>& dict) {
    std::string sb;
    bool add = false;
    for (const auto& kv : dict) {
        if (add) sb.push_back(',');
        else add = true;
        sb.push_back('{');
        sb += kv.first;
        sb.push_back('}');
        sb.push_back(':');
        sb.push_back('{');
        sb += kv.second;
        sb.push_back('}');
    }
    return sb;
}

// 对应 C# Format.SplitWithBoundaries：按 separator 分割，但忽略 {} 内部的分隔符
std::vector<std::string> SplitWithBoundaries(const std::string& s, char separator, bool removeBoundary) {
    std::vector<std::string> result;
    size_t currentStart = 0;
    int depth = 0;

    auto strip = [removeBoundary](std::string seg) {
        if (removeBoundary && seg.size() >= 2 && seg.front() == '{' && seg.back() == '}') {
            seg = seg.substr(1, seg.size() - 2);
        }
        return seg;
    };

    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (depth > 0) --depth;
        } else if (c == separator && depth == 0) {
            if (i > currentStart) result.push_back(strip(s.substr(currentStart, i - currentStart)));
            currentStart = i + 1;
        }
    }
    if (currentStart + 1 <= s.size()) result.push_back(strip(s.substr(currentStart)));
    return result;
}

void HandleReceivedMessage(const std::string& mesg) {
    // 形如 "{header}:{content}"：按顶层 ':' 切分，各段再剥掉自己的大括号
    // 不能先剥整体大括号 —— 那样会把 "header" 和 "content" 之间的分隔结构破坏
    auto kv = SplitWithBoundaries(mesg, ':', true);
    if (kv.size() != 2) return;

    const std::string& header = kv[0];
    const std::string& content = kv[1];
    int64_t now = time::timeMs();

    auto& list = g_recvContent[header];
    for (auto& item : list) {
        if (item.Content == content) {
            item.ReceiveTime = now;  // 同一内容只刷新时间，不重复追加
            return;
        }
    }
    list.push_back(ReceivedMessage{content, now});
}

void ParsePacket(const uint8_t* data, int length) {
    std::string message;
    try {
        ByteReader reader(data, length, 0, length);
        message = Wire<std::string>::Read(reader);
    } catch (const std::exception&) {
        return;  // 坏包直接丢弃
    }

    size_t start = message.find(',');
    size_t end = message.rfind(',');
    if (start == std::string::npos || end == std::string::npos || end <= start) return;

    // 保留两端逗号后切分，空段会被 SplitWithBoundaries 自动跳过
    std::string middle = message.substr(start, end - start + 1);
    for (const auto& part : SplitWithBoundaries(middle, ',', false)) {
        HandleReceivedMessage(part);
    }
}

void BroadcastUpdate() {
    if (!g_sendTimer.Reached()) return;
    g_sendTimer.ReachAfter(Broadcast::BroadcastInterval);
    if (g_sendContent.empty()) return;

    std::string s = ",";
    s += DictionaryToString(g_sendContent);
    s.push_back(',');

    try {
        ByteWriter writer(g_sendBytes, kPacketSize, 0);
        Wire<std::string>::Write(s, writer);
        int sent = ::sendto(g_sender, reinterpret_cast<const char*>(g_sendBytes), writer.index(), 0,
                            reinterpret_cast<const sockaddr*>(&g_broadcastAddr), sizeof(g_broadcastAddr));
        if (sent < 0) throw ProtocolError("sendto 失败");
    } catch (const std::exception& e) {
        LogCaught(e);
        Broadcast::EndBroadcast();
        LogError("广播发送失败，已自动关闭广播");
    }
}

void RecvUpdate() {
    for (;;) {
        sockaddr_in from{};
#if defined(_WIN32)
        int fromLen = sizeof(from);
#else
        socklen_t fromLen = sizeof(from);
#endif
        int received = ::recvfrom(g_receiver, reinterpret_cast<char*>(g_recvBytes), kPacketSize, 0,
                                  reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (received <= 0) return;  // 非阻塞 socket：无数据或出错，本帧结束
        ParsePacket(g_recvBytes, received);
    }
}

void CleanupExpiredMessages() {
    int64_t now = time::timeMs();
    for (auto it = g_recvContent.begin(); it != g_recvContent.end();) {
        auto& list = it->second;
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [now](const ReceivedMessage& m) {
                                      return now - m.ReceiveTime > Broadcast::MessageTimeout;
                                  }),
                   list.end());
        if (list.empty()) it = g_recvContent.erase(it);
        else ++it;
    }
}

}  // namespace

// ---------------- 状态查询 ----------------

bool Broadcast::Sending() { return g_sender != kInvalidSocket; }
bool Broadcast::Receiving() { return g_receiver != kInvalidSocket; }

// ---------------- 发送端 ----------------

std::string Broadcast::GetSubnetBroadcastAddress() {
#if defined(_WIN32)
    ULONG size = 16 * 1024;
    std::vector<uint8_t> buffer(size);
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;

    auto* addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    ULONG ret = ::GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(size);
        addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ret = ::GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size);
    }
    if (ret != NO_ERROR) return "255.255.255.255";

    // 优先无线网卡（对应 C# 的 Wireless80211 过滤），其次任意可用网卡
    for (int pass = 0; pass < 2; ++pass) {
        for (auto* adapter = addresses; adapter != nullptr; adapter = adapter->Next) {
            if (adapter->OperStatus != IfOperStatusUp) continue;
            if (pass == 0 && adapter->IfType != IF_TYPE_IEEE80211) continue;
            if (pass == 1 && adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

            for (auto* uni = adapter->FirstUnicastAddress; uni != nullptr; uni = uni->Next) {
                if (uni->Address.lpSockaddr == nullptr) continue;
                if (uni->Address.lpSockaddr->sa_family != AF_INET) continue;

                auto* sin = reinterpret_cast<sockaddr_in*>(uni->Address.lpSockaddr);
                uint32_t ip = ntohl(sin->sin_addr.s_addr);
                if ((ip >> 24) == 127) continue;  // 跳过 127.0.0.0/8

                unsigned prefix = uni->OnLinkPrefixLength;
                if (prefix > 32) prefix = 32;
                uint32_t mask = prefix == 0 ? 0u : (0xFFFFFFFFu << (32 - prefix));
                uint32_t broadcastIp = (ip & mask) | ~mask;

                char text[INET_ADDRSTRLEN] = {0};
                in_addr addr{};
                addr.s_addr = htonl(broadcastIp);
                if (::inet_ntop(AF_INET, &addr, text, sizeof(text)) == nullptr) continue;
                return std::string(text);
            }
        }
    }
    return "255.255.255.255";
#else
    struct ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) return "255.255.255.255";

    std::string found;
    std::string fallback;
    for (struct ifaddrs* it = list; it != nullptr; it = it->ifa_next) {
        if (it->ifa_addr == nullptr || it->ifa_netmask == nullptr) continue;
        if (it->ifa_addr->sa_family != AF_INET) continue;
        if ((it->ifa_flags & IFF_UP) == 0) continue;
        if ((it->ifa_flags & IFF_LOOPBACK) != 0) continue;

        auto* sin = reinterpret_cast<sockaddr_in*>(it->ifa_addr);
        auto* maskSin = reinterpret_cast<sockaddr_in*>(it->ifa_netmask);
        uint32_t ip = ntohl(sin->sin_addr.s_addr);
        uint32_t mask = ntohl(maskSin->sin_addr.s_addr);
        if (ip == 0) continue;

        in_addr addr{};
        addr.s_addr = htonl((ip & mask) | ~mask);
        char text[INET_ADDRSTRLEN] = {0};
        if (::inet_ntop(AF_INET, &addr, text, sizeof(text)) == nullptr) continue;

        // 无线网卡优先：Linux 下 /sys/class/net/<if>/wireless 存在即为无线
        std::string probe = std::string("/sys/class/net/") + it->ifa_name + "/wireless";
        if (::access(probe.c_str(), F_OK) == 0) {
            found = text;
            break;
        }
        if (fallback.empty()) fallback = text;
    }
    ::freeifaddrs(list);
    if (!found.empty()) return found;
    if (!fallback.empty()) return fallback;
    return "255.255.255.255";
#endif
}

bool Broadcast::StartBroadcast() {
    if (g_sender != kInvalidSocket) return true;

    PlatformInit();
    try {
        ens_socket_t s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == kInvalidSocket) {
            LogError("广播 socket 创建失败");
            return false;
        }

        int on = 1;
        if (::setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof(on)) != 0) {
            LogError("开启 SO_BROADCAST 失败");
            CloseSocket(s);
            return false;
        }

        std::string subnetIp = GetSubnetBroadcastAddress();
        LogInfo(subnetIp);

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(Port));
        if (::inet_pton(AF_INET, subnetIp.c_str(), &addr.sin_addr) != 1) {
            addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        }

        g_broadcastAddr = addr;
        g_sender = s;
        return true;
    } catch (const std::exception& e) {
        LogCaught(e);
        return false;
    }
}

void Broadcast::EndBroadcast() {
    CloseSocket(g_sender);
    std::memset(&g_broadcastAddr, 0, sizeof(g_broadcastAddr));
}

void Broadcast::AddInfo(const std::string& header, const std::string& content) {
    for (auto& kv : g_sendContent) {
        if (kv.first == header) {
            kv.second = content;
            return;
        }
    }
    g_sendContent.emplace_back(header, content);
}

void Broadcast::RemoveInfo(const std::string& header) {
    g_sendContent.erase(std::remove_if(g_sendContent.begin(), g_sendContent.end(),
                                       [&header](const std::pair<std::string, std::string>& kv) {
                                           return kv.first == header;
                                       }),
                        g_sendContent.end());
}

void Broadcast::ClearSendContent() { g_sendContent.clear(); }

// ---------------- 接收端 ----------------

bool Broadcast::StartRecv() {
    if (g_receiver != kInvalidSocket) {
        LogWarning("接收已经开启");
        return true;
    }

    PlatformInit();
    try {
        ens_socket_t s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == kInvalidSocket) {
            LogError("广播接收 socket 创建失败");
            return false;
        }

        // 同机多进程可同时接收（C# 未设，此处放开以便 host/client 同机联调）
        int reuse = 1;
        ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        local.sin_port = htons(static_cast<uint16_t>(Port));
        if (::bind(s, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
            LogError("广播端口绑定失败：" + std::to_string(Port));
            CloseSocket(s);
            return false;
        }

        if (!SetNonBlocking(s)) {
            LogError("广播接收 socket 设为非阻塞失败");
            CloseSocket(s);
            return false;
        }

        g_receiver = s;
        return true;
    } catch (const std::exception& e) {
        LogCaught(e);
        return false;
    }
}

void Broadcast::EndRecv() {
    CloseSocket(g_receiver);
}

bool Broadcast::TryGetContents(const std::string& header, std::vector<ReceivedMessage>& contents) {
    auto it = g_recvContent.find(header);
    if (it == g_recvContent.end()) return false;
    contents = it->second;
    return true;
}

void Broadcast::ClearRecvContent() { g_recvContent.clear(); }

// ---------------- 驱动 ----------------

void Broadcast::Update() {
    if (g_sender != kInvalidSocket) BroadcastUpdate();
    if (g_receiver != kInvalidSocket) RecvUpdate();

    if (g_cleanTimer.Reached()) {
        g_cleanTimer.ReachAfter(CleanupExpiredMessagesInterval);
        CleanupExpiredMessages();
    }
}

void Broadcast::ShutDown() {
    EndBroadcast();
    EndRecv();
}

}  // namespace ens
