#include "ens/instance.hpp"

namespace ens {

bool EnsInstance::enableBitTransform = false;
bool EnsInstance::DevelopmentDebug = false;

int64_t EnsInstance::DisconnectThreshold = 3000;
int64_t EnsInstance::HeartbeatMsgInterval = 200;
int64_t EnsInstance::ReliableKeyExistTime = 3000;
int64_t EnsInstance::UnconfirmedKeySendInterval = 50;
int64_t EnsInstance::ReceiverKeyExistTime = 2000;
int64_t EnsInstance::StriveKeySendInterval = 10;
int EnsInstance::StriveKeyResendCount = 3;

int16_t EnsInstance::LocalClientId = -1;
int32_t EnsInstance::PresentRoomId = 0;
int32_t EnsInstance::LocalClientDelay = 20;
int64_t EnsInstance::ServerTimeMs = 0;
int EnsInstance::frameRate = 0;

Event<> EnsInstance::OnConnectionRejected;
Event<> EnsInstance::OnServerConnect;
Event<> EnsInstance::OnServerDisconnect;
Event<int16_t> EnsInstance::OnClientJoin;
Event<int16_t> EnsInstance::OnClientExit;
Event<> EnsInstance::OnCreateRoom;
Event<> EnsInstance::OnJoinRoom;
Event<> EnsInstance::OnExitRoom;

std::shared_ptr<EnsServer> EnsInstance::Server;
std::shared_ptr<EnsClient> EnsInstance::Client;
std::shared_ptr<EnsHost> EnsInstance::Host;

bool EnsInstance::RoomExitInvoke = true;
bool EnsInstance::ServerDisconnectInvoke = true;
bool EnsInstance::ClientConnectRejected = false;

}  // namespace ens
