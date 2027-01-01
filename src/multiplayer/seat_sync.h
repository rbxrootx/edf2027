#pragma once

#include "protocol.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>

namespace edf::net {

// Each process has its own generation and seat identifiers. Lock the first
// real sample until a new deployment or a different authenticated pilot.
struct Deployment {
  uint64_t generation = 0, occupant = 0;
  PilotLoadout gear;
  PilotLoadout Enter(uint64_t world, uint64_t who, PilotLoadout proposed) {
    if (!proposed.wing_diver) proposed.weapon_ids = {};
    else proposed.ranger = kNoRangerSlots;
    if (!world || !who || generation != world || occupant != who)
      *this = {world, who, proposed};
    return gear;
  }
};

// All coordinates are centimetres. Keep the local, already collision-tested
// motion since a host sample instead of rewinding the owner on every packet.
// The bridge calls Record once per engine tick and Accept once per snapshot.
class OwnerPrediction {
 public:
  using Position = std::array<float, 3>;
  void Reset() { *this = {}; }

  void Record(uint32_t tick, Position at) {
    if (!tick) return;
    history_[tick % history_.size()] = {tick, at};
  }

  void Accept(uint32_t acknowledged, Position host, Position current) {
    const auto& sample = history_[acknowledged % history_.size()];
    const bool known = acknowledged && sample.tick == acknowledged;
    if (known && last_ack_ == acknowledged) return;
    last_ack_ = acknowledged;
    float distance_sq = 0;
    for (size_t axis = 0; axis < host.size(); ++axis) {
      pending_[axis] = host[axis] - (known ? sample.at[axis] : current[axis]);
      distance_sq += pending_[axis] * pending_[axis];
    }
    // Below 2 cm the error is mostly native collision/quantization jitter.
    // Large authoritative warps and first placement are applied immediately.
    left_ = !std::isfinite(distance_sq) || distance_sq < 4.0f ? 0 :
        !placed_ || distance_sq > 250.0f * 250.0f ? 1 : 3;
    placed_ = true;
  }

  std::optional<Position> Advance(Position current) {
    if (!left_) return std::nullopt;
    for (size_t axis = 0; axis < current.size(); ++axis) {
      const float applied = pending_[axis] / float(left_);
      current[axis] += applied;
      pending_[axis] -= applied;
      // Rebase all recent samples so subsequent host acknowledgments do
      // not correct a second time for the very same discrepancy.
      for (auto& sample : history_) sample.at[axis] += applied;
    }
    --left_;
    return current;
  }

 private:
  struct Sample { uint32_t tick = 0; Position at{}; };
  std::array<Sample, 128> history_{};
  uint32_t last_ack_ = 0;
  Position pending_{};
  unsigned left_ = 0;
  bool placed_ = false;
};

// Under the bridge lock, mirror the host on the joining machine's spare
// native seat. Never use a standalone sandbox roster, a disabled seat or a
// stale packet as XInput. A physical second controller always keeps priority
// until a bridge-owned native actor has been validated.
class MirrorPilot {
 public:
  using Clock = std::chrono::steady_clock;
  void Reset() { *this = {}; }

  void Observe(const WorldSnapshot* snapshot, uint16_t mission, uint16_t owner,
               uint64_t epoch, Clock::time_point now = Clock::now()) {
    if (!snapshot || !owner || !epoch || !snapshot->tick || !mission ||
        snapshot->host_mission != mission || mission == kSandbox) {
      Reset();
      return;
    }
    if (epoch != epoch_ || snapshot->host_generation != generation_) {
      Reset();
      epoch_ = epoch;
      generation_ = snapshot->host_generation;
    }
    if (tick_ == snapshot->tick) return;
    tick_ = snapshot->tick;
    const auto host = std::find_if(snapshot->players.begin(), snapshot->players.end(),
        [&](const PlayerState& player) {
          return player.id && player.id != owner && player.pilot.seat == PilotSeat::kHost &&
                 player.active && player.health_valid && player.alive && ValidPilot(player.pilot);
        });
    if (host == snapshot->players.end()) {
      // Presence can briefly disappear when the owner is down or during
      // network hiccups. Neutralize now and release the seat after the grace.
      active_ = false;
      return;
    }
    if (host->id != player_.id) ready_ = false;
    player_ = *host;
    received_ = now;
    active_ = true;
  }

  uint16_t player_id(Clock::time_point now = Clock::now()) const {
    return Fresh(now, std::chrono::seconds(1)) ? player_.id : 0;
  }

  bool wing_diver() const { return player_.pilot.wing_diver; }
  PilotLoadout Loadout() const {
    return {player_.pilot.wing_diver, player_.pilot.weapon_ids, player_.pilot.ranger};
  }
  uint32_t tick() const { return tick_; }
  void SetReady(bool ready) { ready_ = ready && player_.id; }

  const PlayerState* Pose(Clock::time_point now = Clock::now()) const {
    return ready_ && active_ && Fresh(now, std::chrono::milliseconds(300)) ? &player_ : nullptr;
  }

  std::optional<InputCommand> Read(Clock::time_point now = Clock::now()) const {
    if (!ready_) return std::nullopt;
    InputCommand input;
    if (Pose(now)) {
      input.gameplay_active = true;
      // A mirrored player must not open another person's pause menu.
      input.buttons = player_.buttons & ~uint16_t{0x0010};
      input.left_trigger = player_.left_trigger;
      input.right_trigger = player_.right_trigger;
      input.move_x = player_.pilot.move_x;
      input.move_y = player_.pilot.move_y;
      input.aim_yaw_mrad = player_.pilot.aim_yaw_mrad;
      input.aim_pitch_mrad = player_.pilot.aim_pitch_mrad;
      input.simulation_tick = player_.pilot.simulated_input_tick;
      input.wing_diver = player_.pilot.wing_diver;
      input.weapon_slot = player_.pilot.slot;
      input.weapon_ids = player_.pilot.weapon_ids;
      input.ranger = player_.pilot.ranger;
    }
    return input;
  }

 private:
  bool Fresh(Clock::time_point now, Clock::duration threshold) const {
    return player_.id && now >= received_ && now - received_ <= threshold;
  }
  uint64_t epoch_ = 0, generation_ = 0;
  uint32_t tick_ = 0;
  PlayerState player_;
  Clock::time_point received_{};
  bool ready_ = false, active_ = false;
};
}  // namespace edf::net
