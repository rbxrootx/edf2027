#include "relay.h"

#include "enet_lifecycle.h"
#include "resolve_ipv4.h"
#include <sodium.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <memory>
#include <span>

namespace edf::net {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Byte = unsigned char;
constexpr size_t kHeader = 22, kMac = crypto_auth_hmacsha256_BYTES, kMaxPayload = 1500;
constexpr Byte kKeepalive = 0, kDatagram = 1, kWaiting = 2, kPaired = 3, kLeave = 4;

struct Sockets {
  ENetSocket game = ENET_SOCKET_NULL, relay = ENET_SOCKET_NULL;
  ENetAddress local{}, remote{}, seat{};
  std::array<Byte, crypto_auth_hmacsha256_KEYBYTES> key{};
  uint64_t serial = 0;
  std::array<Byte, 8> session{};
  Byte role = 0;
  bool acquired = false;
  ~Sockets() {
    if (game != ENET_SOCKET_NULL) enet_socket_destroy(game);
    if (relay != ENET_SOCKET_NULL) enet_socket_destroy(relay);
    sodium_memzero(key.data(), key.size());
    if (acquired) ReleaseENet();
  }
  bool Open(const Invite& route, bool host) {
    acquired = AcquireENet();
    if (!acquired || sodium_init() < 0 || !IsHex(route.relay_ticket, key.size() * 2) ||
        sodium_hex2bin(key.data(), key.size(), route.relay_ticket.data(),
                       route.relay_ticket.size(), nullptr, nullptr, nullptr) != 0) return false;
    randombytes_buf(session.data(), session.size());
    role = host ? 0 : 1;
    game = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    relay = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (game == ENET_SOCKET_NULL || relay == ENET_SOCKET_NULL ||
        enet_address_set_host_ip(&local, "127.0.0.1") ||
        enet_socket_bind(game, &local) || enet_socket_get_address(game, &local) ||
        enet_socket_set_option(game, ENET_SOCKOPT_NONBLOCK, 1) ||
        enet_socket_set_option(relay, ENET_SOCKOPT_NONBLOCK, 1)) return false;
    seat.host = local.host;
    seat.port = host ? 27717 : 0;
    return true;
  }
  static void Send(ENetSocket socket, ENetAddress target, Byte* data, size_t size) {
    ENetBuffer buffer{};
    buffer.data = data;
    buffer.dataLength = size;
    enet_socket_send(socket, &target, &buffer, 1);
  }
  void Wrap(std::span<const Byte> payload, bool leaving = false) {
    std::array<Byte, kHeader + kMaxPayload + kMac> frame{};
    std::memcpy(frame.data(), "EDF2", 4);
    frame[4] = role;
    frame[5] = leaving ? kLeave : (payload.empty() ? kKeepalive : kDatagram);
    std::copy(session.begin(), session.end(), frame.begin() + 6);
    ++serial;
    for (int i = 0; i < 8; ++i) frame[21 - i] = static_cast<Byte>(serial >> (8 * i));
    std::copy(payload.begin(), payload.end(), frame.begin() + kHeader);
    const size_t size = kHeader + payload.size();
    crypto_auth_hmacsha256(frame.data() + size, frame.data(), size, key.data());
    Send(relay, remote, frame.data(), size + kMac);
  }
  void Pump(std::stop_token stop, std::atomic<RelayBridge::State>& status) {
    using State = RelayBridge::State;
    std::array<Byte, kHeader + kMaxPayload + kMac> frame{};
    auto next = Clock::now(), seen = next;
    while (!stop.stop_requested()) {
      const auto now = Clock::now();
      if (now >= next) {
        Wrap({});
        next = now + 1s;
        if (now - seen > 6s) status = State::kUnreachable;
      }
      for (auto socket : {game, relay}) {
        for (int i = 0; i < 96; ++i) {
          ENetAddress source{};
          ENetBuffer buf{};
          buf.data = frame.data();
          buf.dataLength = frame.size();
          int n = enet_socket_receive(socket, &source, &buf, 1);
          if (n <= 0) break;
          if (socket == game) {
            if (source.host != local.host || (seat.port && seat.port != source.port) ||
                size_t(n) > kMaxPayload) continue;
            if (!seat.port) seat.port = source.port;
            Wrap({frame.data(), size_t(n)});
          } else {
            if (source.host != remote.host || source.port != remote.port || size_t(n) < kHeader + kMac ||
                std::memcmp(frame.data(), "EDF2", 4)) continue;
            const size_t size = n - kMac;
            if (crypto_auth_hmacsha256_verify(frame.data() + size, frame.data(), size, key.data()) != 0) continue;
            if (frame[4] == role && (frame[5] == kWaiting || frame[5] == kPaired) &&
                size == kHeader && std::equal(session.begin(), session.end(), frame.begin() + 6)) {
              seen = now;
              status = frame[5] == kPaired ? State::kPaired : State::kWaiting;
            } else if (frame[4] == (role ^ 1) && frame[5] == kDatagram && size > kHeader && seat.port) {
              Send(game, seat, frame.data() + kHeader, size - kHeader);
            }
          }
        }
      }
      std::this_thread::sleep_for(2ms);
    }
    // Release a private seat promptly for a new game socket. A lost
    // datagram or older relay still falls back to its idle timeout.
    Wrap({}, true);
  }
};
}  // namespace

bool RelayBridge::Start(const Invite& route, bool host, std::string& error) {
  Stop();
  auto sockets = std::make_unique<Sockets>();
  if (!sockets->Open(route, host)) {
    error = "Could not open the local relay sockets";
    return false;
  }
  local_port_ = sockets->local.port;
  state_ = State::kContacting;
  try {
    worker_ = std::jthread([this, s = std::move(sockets), address = route.address](std::stop_token stop) {
      if (!ResolveIPv4(address.host, address.port, 4s, [&] { return stop.stop_requested(); }, s->remote)) {
        state_ = State::kUnreachable;
        return;
      }
      s->Pump(stop, state_);
    });
  } catch (const std::exception&) {
    error = "Could not start relay worker";
    Stop();
    return false;
  }
  return true;
}

void RelayBridge::Stop() {
  if (worker_.joinable()) { worker_.request_stop(); worker_.join(); }
  state_ = State::kStopped;
  local_port_ = 0;
}
}  // namespace edf::net
