#pragma once

#include "client_session.h"
#include "invite.h"
#include "local_server_host.h"
#include "online_room.h"
#include "../wing_diver.h"
#include <sodium.h>

namespace edf::net {
inline std::string NewRoomCode() {
  if (sodium_init() < 0) return {};
  std::array<unsigned char, 12> bytes{};
  randombytes_buf(bytes.data(), bytes.size());
  std::array<char, 25> result{};
  sodium_bin2hex(result.data(), result.size(), bytes.data(), bytes.size());
  return result.data();
}

inline void LeaveRoom() {
  ClientSession::Global().Disconnect();
  const auto bridge = GetLocalHostEngineBridge();
  std::lock_guard lock(bridge->mutex);
  if (bridge->host && bridge->host->running()) bridge->host->Stop();
  bridge->relay.Stop();
}

inline void SetRoomLoadout(RoomAccess& access) {
  access.arsenal_version = edf::wing::ArsenalVersion();
  access.loadout = {};
  access.loadout.wing_diver = edf::wing::Selected();
  if (access.loadout.wing_diver) access.loadout.weapon_ids = edf::wing::Equipped();
}

inline bool EnterRoom(const Invite& invite, bool host, std::string& error) {
  if (!IsHex(invite.code, 24)) {
    error = "Invalid invitation";
    return false;
  }
  const auto bridge = GetLocalHostEngineBridge();
  std::lock_guard lock(bridge->mutex);
  auto room = OnlineRoom::FromEnvironment();
  if (room.name.empty() || room.name == "EDF Player") room.name = host ? "Ranger 1" : "Ranger 2";
  if (edf::wing::Loading()) {
    error = "Wing arsenal loading. Try again.";
    return false;
  }
  room.access.code = invite.code;
  SetRoomLoadout(room.access);
  const bool relayed = !invite.relay_ticket.empty();
  auto& session = ClientSession::Global();
  if (!bridge->host || bridge->host->running() || session.connected()) {
    error = "Leave your current session first";
    return false;
  }
  bridge->relay.Stop();
  if (relayed && !bridge->relay.Start(invite, host, error)) return false;
  const auto* automated = std::getenv("EDF_AUTOMATED_TEST");
  const bool local_only = relayed || (automated && std::string_view(automated) == "1");
  if (host && !bridge->host->Start(bridge->scripts_directory, &error, room.access, local_only)) {
    bridge->relay.Stop();
    return false;
  }
  const auto target = host ? "127.0.0.1:27717" :
      (relayed ? bridge->relay.EndpointForGame() : invite.address.Text());
  std::string pin;
  if (relayed && !host) {
    // Guest relay sockets get random loopback ports. Scope TOFU to the relay
    // ticket instead of reusing another player's loopback pin.
    std::array<unsigned char, 32> id{};
    std::array<char, 65> hex{};
    crypto_generichash(id.data(), id.size(), reinterpret_cast<const unsigned char*>(
        invite.relay_ticket.data()), invite.relay_ticket.size(), nullptr, 0);
    sodium_bin2hex(hex.data(), hex.size(), id.data(), id.size());
    pin = "relay-" + std::string(hex.data());
  }
  if (!session.Connect(target, room.name, &error, room.access, pin)) {
    if (host) bridge->host->Stop();
    bridge->relay.Stop();
    return false;
  }
  return true;
}
}  // namespace edf::net
