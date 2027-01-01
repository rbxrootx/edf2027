#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace edf::physics {
// The stock effect's scale provides an approximate world radius, independent
// of gameplay damage. No guest pointers or commands enter the effects queue.
struct Blast {
  float x=0, y=0, z=0, radius=0;
  uint32_t tick=0;
};
struct Impact {
  float x=0, y=0, z=0, strength=0; // normalized intensity of the ground contact
  uint32_t tick=0;
};

// Each visual pass reads with its own cursor. A slow reader keeps the newest
// events without building up a backlog or stalling the game on allocations.
template<class Event,size_t Size>
class EffectHistory {
 public:
  static constexpr size_t capacity=Size;
  void Publish(Event e) {
    if(!(std::abs(e.x)<100000.f && std::abs(e.y)<100000.f && std::abs(e.z)<100000.f)) return;
    if constexpr(std::is_same_v<Event,Blast>) {
      if(!std::isfinite(e.radius) || e.radius<=0) return;
      e.radius=std::clamp(e.radius,.05f,128.f);
    } else {
      if(!(e.strength>0 && e.strength<=1)) return;
    }
    std::lock_guard lock(mutex_);
    ring_[sequence_%capacity]=e;
    ++sequence_;
  }
  size_t Read(uint64_t& cursor,std::span<Event> output) const {
    std::lock_guard lock(mutex_);
    const auto pending=sequence_-std::min(sequence_,cursor);
    const size_t count=std::min({size_t(pending),capacity,output.size()});
    for(size_t i=0;i<count;++i) output[i]=ring_[(sequence_-count+i)%capacity];
    cursor=sequence_;
    return count;
  }
 private:
  mutable std::mutex mutex_;
  uint64_t sequence_=0;
  std::array<Event,capacity> ring_{};
};
using BlastHistory=EffectHistory<Blast,64>;
using ImpactHistory=EffectHistory<Impact,32>;
inline BlastHistory& ExplosionEvents() {
  static BlastHistory history;
  return history;
}
inline ImpactHistory& GroundContacts() {
  static ImpactHistory history;
  return history;
}
inline size_t BlastsSince(uint64_t& cursor,std::span<Blast> output) {
  return ExplosionEvents().Read(cursor,output);
}
inline size_t ImpactsSince(uint64_t& cursor,std::span<Impact> output) {
  return GroundContacts().Read(cursor,output);
}
} // namespace edf::physics
