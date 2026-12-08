// 房间与房间管理器（对齐 C# EnsRoom / EnsRoomManager）
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>

#include "ens/node.hpp"

namespace ens {

class EnsRoom {
public:
    static constexpr int kRoomIdStart = 10000;

    explicit EnsRoom(int id) : RoomId(id) {}
    virtual ~EnsRoom() = default;

    virtual void Join(std::shared_ptr<EnsConnection> conn);
    virtual void Exit(std::shared_ptr<EnsConnection> conn);
    virtual void RecvEvent(int32_t type, const std::string& content) { (void)type; (void)content; }
    virtual void ShutDown();
    virtual void Update() {}

    template <class Body>
    void Broadcast(Delivery delivery, Body body) {
        for (auto& kv : ClientConnections) kv.second->Send(delivery, body);
    }
    template <class Body>
    void Broadcast(int16_t ignore, Delivery delivery, Body body) {
        for (auto& kv : ClientConnections)
            if (kv.second->ClientId != ignore) kv.second->Send(delivery, body);
    }
    template <class Body>
    void PTP(int16_t id, Delivery delivery, Body body) {
        auto it = ClientConnections.find(id);
        if (it != ClientConnections.end()) it->second->Send(delivery, body);
    }

    int RoomId = 0;
    std::unordered_map<int16_t, std::shared_ptr<EnsConnection>> ClientConnections;

protected:
    EnsRoom() = default;

private:
    static EnsRoom& InstanceRoom();
};

class EnsRoomManager {
public:
    static constexpr int kRoomIdStart = EnsRoom::kRoomIdStart;

    EnsRoomManager();
    virtual ~EnsRoomManager() = default;

    virtual bool CreateRoom(std::shared_ptr<EnsConnection> conn, int32_t& code);
    virtual bool JoinRoom(std::shared_ptr<EnsConnection> conn, int32_t id, int32_t& code);
    virtual bool ExitRoom(std::shared_ptr<EnsConnection> conn, int32_t& id);
    virtual void RecvEvent(std::shared_ptr<EnsConnection> conn, int32_t type, const std::string& content) {
        (void)conn; (void)type; (void)content;
    }
    virtual void ShutDown();
    virtual void Update() {}

    std::map<int32_t, std::shared_ptr<EnsRoom>> rooms;
    int32_t RoomId = kRoomIdStart;
    static bool PrintRoomData;

    static EnsRoomManager* Instance;
};

}  // namespace ens
