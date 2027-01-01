#pragma once

#include "protocol.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>

namespace edf::net {

// Only game-thread code records native destruction. The server thread copies
// small pages of value types, and never observes a native object or pointer.
class MapDamageJournal {
 public:
  static MapDamageJournal& Local() {
    static MapDamageJournal journal;
    return journal;
  }

  void Begin(uint64_t generation) {
    std::lock_guard lock(mutex_);
    generation_.store(generation);
    items_.clear();
    seen_.clear();
  }

  uint64_t generation() const { return generation_.load(); }

  bool Record(uint64_t generation, MapDamage item) {
    if (!generation || !ValidMapDamage(item)) return false;
    std::lock_guard lock(mutex_);
    if (generation != generation_.load() || items_.size() >= kMapDamageHistory ||
        !seen_.insert(item).second) return false;
    items_.push_back(item);
    return true;
  }

  MapDamagePage Read(uint64_t generation, uint16_t offset) const {
    std::lock_guard lock(mutex_);
    if (!generation || generation != generation_.load() || offset >= items_.size()) return {};
    const size_t end = std::min(items_.size(), offset + kMapDamagePageSize);
    MapDamagePage page{generation, offset};
    page.items.assign(items_.begin() + offset, items_.begin() + end);
    return page;
  }

 private:
  std::atomic<uint64_t> generation_{0};
  mutable std::mutex mutex_;
  std::set<MapDamage> seen_;
  std::vector<MapDamage> items_;
};

// A reconnect and a locally restarted mission both need to replay the
// authoritative history, even when the other machine has not reloaded.
struct MapDamageCursor {
  uint64_t epoch = 0, host = 0, local = 0;
  size_t offset = 0;
  void Enter(uint64_t session, uint64_t generation, uint64_t world) {
    if (epoch != session || host != generation || local != world)
      *this = {session, generation, world, 0};
  }
};

}  // namespace edf::net
