#include "ens/room.hpp"

#include "ens/instance.hpp"
#include "ens/log.hpp"
#include "ens/proto.hpp"

namespace ens {

bool EnsRoomManager::PrintRoomData = false;
EnsRoomManager* EnsRoomManager::Instance = nullptr;

EnsRoom& EnsRoom::InstanceRoom() {
    static EnsRoom dummy(kRoomIdStart);
    return dummy;
}

void EnsRoom::Join(std::shared_ptr<EnsConnection> conn) {
    if (!conn) return;
    ClientConnections[conn->ClientId] = conn;
    conn->room = this;

    MsgE_SC body;
    body.eventId = 1;
    body.clientId = conn->ClientId;
    Broadcast(conn->ClientId, Delivery::Reliable, body);
}

void EnsRoom::Exit(std::shared_ptr<EnsConnection> conn) {
    if (!conn) return;
    ClientConnections.erase(conn->ClientId);
    conn->room = nullptr;

    MsgE_SC body;
    body.eventId = 2;
    body.clientId = conn->ClientId;
    Broadcast(conn->ClientId, Delivery::Reliable, body);

    if (ClientConnections.empty()) ShutDown();
}

void EnsRoom::ShutDown() {
    MsgR_SC body;
    body.type = 1;
    Broadcast(Delivery::Reliable, body);

    if (EnsRoomManager::Instance != nullptr) EnsRoomManager::Instance->rooms.erase(RoomId);
    for (auto& kv : ClientConnections)
        if (kv.second) kv.second->room = nullptr;
    ClientConnections.clear();
}

EnsRoomManager::EnsRoomManager() {
    RoomId = kRoomIdStart;
    Instance = this;
}

bool EnsRoomManager::CreateRoom(std::shared_ptr<EnsConnection> conn, int32_t& code) {
    if (!conn || conn->room != nullptr) {
        code = 0;
        return false;
    }
    auto room = std::make_shared<EnsRoom>(RoomId);
    rooms[RoomId] = room;
    room->Join(conn);
    RoomId += 1;
    code = conn->room->RoomId;
    if (PrintRoomData) LogInfo("房间已创建：" + std::to_string(code));
    return true;
}

bool EnsRoomManager::JoinRoom(std::shared_ptr<EnsConnection> conn, int32_t id, int32_t& code) {
    if (!conn || conn->room != nullptr) {
        code = 1;
        return false;
    }
    auto it = rooms.find(id);
    if (it == rooms.end()) {
        code = 0;
        return false;
    }
    it->second->Join(conn);
    code = it->second->RoomId;
    if (PrintRoomData) LogInfo("加入房间：" + std::to_string(code));
    return true;
}

bool EnsRoomManager::ExitRoom(std::shared_ptr<EnsConnection> conn, int32_t& id) {
    if (!conn || conn->room == nullptr) {
        id = 0;
        return false;
    }
    conn->room->Exit(conn);
    id = 0;
    return true;
}

void EnsRoomManager::ShutDown() {
    std::vector<std::shared_ptr<EnsRoom>> all;
    all.reserve(rooms.size());
    for (auto& kv : rooms) all.push_back(kv.second);
    for (auto& room : all) room->ShutDown();
    rooms.clear();
    if (Instance == this) Instance = nullptr;
}

}  // namespace ens
