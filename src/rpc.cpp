#include "ens/rpc.hpp"

#include <cstring>
#include <mutex>
#include <unordered_map>

#include "ens/instance.hpp"
#include "ens/log.hpp"
#include "ens/node.hpp"
#include "ens/proto.hpp"
#include "ens/room.hpp"

namespace ens {

namespace {
std::mutex g_rpcMutex;
std::unordered_map<uint8_t, RpcWire::ClientHandler> g_clientListeners;
std::unordered_map<uint8_t, RpcWire::ServerHandler> g_serverListeners;
}  // namespace

void RpcWire::AddClient(uint8_t id, ClientHandler handler) {
    std::lock_guard<std::mutex> lock(g_rpcMutex);
    g_clientListeners[id] = std::move(handler);
}

void RpcWire::AddServer(uint8_t id, ServerHandler handler) {
    std::lock_guard<std::mutex> lock(g_rpcMutex);
    g_serverListeners[id] = std::move(handler);
}

void RpcWire::RemoveClient(uint8_t id) {
    std::lock_guard<std::mutex> lock(g_rpcMutex);
    g_clientListeners.erase(id);
}

void RpcWire::RemoveServer(uint8_t id) {
    std::lock_guard<std::mutex> lock(g_rpcMutex);
    g_serverListeners.erase(id);
}

void RpcWire::DispatchClient(uint8_t id, const uint8_t* data, const Segment& param) {
    ClientHandler handler;
    {
        std::lock_guard<std::mutex> lock(g_rpcMutex);
        auto it = g_clientListeners.find(id);
        if (it == g_clientListeners.end()) {
            LogWarning("收到未注册的 ClientRpc：rpcId=" + std::to_string(id));
            return;
        }
        handler = it->second;
    }
    handler(data, param);
}

void RpcWire::DispatchServer(int16_t clientId, int32_t roomId, uint8_t id, const uint8_t* data,
                             const Segment& param) {
    ServerHandler handler;
    {
        std::lock_guard<std::mutex> lock(g_rpcMutex);
        auto it = g_serverListeners.find(id);
        if (it == g_serverListeners.end()) {
            LogWarning("收到未注册的 ServerRpc：rpcId=" + std::to_string(id));
            return;
        }
        handler = it->second;
    }
    handler(clientId, roomId, data, param);
}

void RpcWire::CallClientDirect(int32_t roomId, uint8_t id, Delivery delivery, const uint8_t* param, int length) {
    if (!EnsInstance::Server || !EnsInstance::Server->RoomManager) {
        LogError("当前状态不能发送 ClientRpc：服务器未启动");
        return;
    }
    auto& rooms = EnsInstance::Server->RoomManager->rooms;
    auto it = rooms.find(roomId);
    if (it == rooms.end()) {
        LogError("当前房间 " + std::to_string(roomId) + " 不存在，ClientRpc 未发送");
        return;
    }

    uint8_t buffer[kRpcParamBufferSize];
    buffer[0] = id;
    if (length > 0) std::memcpy(buffer + 1, param, static_cast<size_t>(length));

    MsgF body;
    body.rpcId = id;
    body.paramData = buffer;
    body.param = Segment(1, length);
    it->second->Broadcast(delivery, body);
}

void RpcWire::CallServerDirect(uint8_t id, Delivery delivery, const uint8_t* param, int length) {
    if (!EnsInstance::Client) {
        LogError("当前状态不能发送 ServerRpc：客户端未启动");
        return;
    }
    uint8_t buffer[kRpcParamBufferSize];
    buffer[0] = id;
    if (length > 0) std::memcpy(buffer + 1, param, static_cast<size_t>(length));

    MsgF body;
    body.rpcId = id;
    body.paramData = buffer;
    body.param = Segment(1, length);
    EnsInstance::Client->Send(delivery, body);
}

}  // namespace ens
