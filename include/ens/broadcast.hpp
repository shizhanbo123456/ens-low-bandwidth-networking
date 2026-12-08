// 局域网 UDP 广播发现（对应 C# ProtocolWrapper.Broadcast）
//
// 用途：同网段内互相发现主机/房间，不参与 RPC 主链路。
//
// 报文格式（与 C# 完全一致）：
//   Wire<std::string>  = [len:1][UTF-8 内容]
//   内容 = "," + "{header}:{content},{header}:{content}" + ","
//        （C# Format.DictionaryToString(wrapAll:false, addboundary:true)）
//   例： ",{name}:room-1,{port}:7777,"
//
// 本类全静态、单线程驱动（与 C# static class 一一对应）：
//   Update() 由主循环调用，内部完成「定时发包 / 收包 / 清理过期」。
//   与 C# 一样不做内部加锁 —— AddInfo/TryGetContents 请与 Update 在同一线程调用。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ens {

// 对应 C# struct ReceivedMessage
struct ReceivedMessage {
    std::string Content;
    int64_t ReceiveTime = 0;  // ens::time::timeMs()
};

class Broadcast {
public:
    // ---- 可调参数（对齐 C# 同名静态字段）----
    static int Port;                               // C# Port = 9900
    static int64_t BroadcastInterval;              // C# broadcastInterval = 1000ms
    static int64_t CleanupExpiredMessagesInterval;  // C# CleanupExpiredMessagesInterval = 500ms
    static int64_t MessageTimeout;                 // C# messageTimeout = 5000ms

    static bool Sending();
    static bool Receiving();

    // ---- 发送端 ----
    static bool StartBroadcast();
    static void EndBroadcast();
    static void AddInfo(const std::string& header, const std::string& content);
    static void RemoveInfo(const std::string& header);
    static void ClearSendContent();

    // ---- 接收端 ----
    static bool StartRecv();
    static void EndRecv();
    // 取出某 header 下当前（未超时）的全部内容；无该 header 返回 false
    static bool TryGetContents(const std::string& header, std::vector<ReceivedMessage>& contents);
    static void ClearRecvContent();

    // ---- 驱动 ----
    static void Update();
    // 便捷：同时关闭收发
    static void ShutDown();

    // 本机子网广播地址；取不到网卡时返回 "255.255.255.255"
    static std::string GetSubnetBroadcastAddress();
};

}  // namespace ens
