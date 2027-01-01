#pragma once

#include "protocol.h"

#include <cstdlib>
#include <string>

namespace edf::net {

// Launcher options live only for this run. Never save an invite with the game
// settings or put the room code on the command line or in the log.
struct OnlineRoom {
  std::string name = "EDF Player";
  std::string endpoint;
  RoomAccess access;
  bool host = false;

  static OnlineRoom FromEnvironment() {
    OnlineRoom room;
    if (const char* name = std::getenv("EDF_COOP_NAME")) room.name = name;
    if (const char* address = std::getenv("EDF_COOP_JOIN")) room.endpoint = address;
    if (const char* code = std::getenv("EDF_COOP_CODE")) room.access.code = code;
    if (const char* mods = std::getenv("EDF_COOP_CONTENT")) room.access.content = mods;
    if (const char* mode = std::getenv("EDF_COOP_HOST")) room.host = std::string_view(mode) == "1";
    if (room.host) room.endpoint = "127.0.0.1:27717";
    return room;
  }
};

}  // namespace edf::net
