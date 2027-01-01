#pragma once
#include "invite.h"

#include <atomic>
#include <string>
#include <thread>

namespace edf::net {

// A private two-seat datagram bridge. Both PCs dial out. The existing game
// transport still performs its own host verification and encrypted handshake.
class RelayBridge {
 public:
  enum class State { kStopped, kContacting, kWaiting, kPaired, kUnreachable };
  ~RelayBridge() { Stop(); }
  bool Start(const Invite& route, bool host, std::string& error);
  void Stop();
  std::string EndpointForGame() const { return "127.0.0.1:" + std::to_string(local_port_); }
  State state() const { return state_.load(); }
 private:
  std::jthread worker_;
  std::atomic<State> state_{State::kStopped};
  uint16_t local_port_ = 0;
};

}  // namespace edf::net
