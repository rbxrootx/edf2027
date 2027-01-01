#pragma once
#include "blasts.h"
#include "../native_graphics/native_render_entry.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>

namespace edf::physics {
inline constexpr uint32_t kBrokenPiece = 0x820077f4u;
inline constexpr uint32_t kBrokenObject = 0x820077d8u;
inline constexpr uint32_t kLocalPlayer = 0x8200479cu;
inline constexpr size_t kMaxDebrisBodies = 160;
inline constexpr size_t kMaxDebrisParts = 64;
inline constexpr size_t kMaxDebrisMeshes = 128;
inline constexpr size_t kMaxBurstImpulses = 12;

struct DebrisMesh {
  uint32_t bone=0;
  std::array<float,3> centre{},half{};
};
inline constexpr size_t kMaxStandingBuildings=48;
struct StandingBox {
  uint32_t object=0;
  uint64_t lifetime=0;
  std::array<float,16> bounds{};
  bool operator==(const StandingBox&) const=default;
};
using ReadBuildings=std::function<size_t(const std::array<float,3>&,std::span<StandingBox>)>;
struct DebrisFrameStats {
  uint64_t tick=0;
  unsigned active=0,created=0,retired=0,building_parts=0,contacts=0,ground_hits=0,awake=0;
  unsigned blasts=0,dropped=0,invalid=0,steps=0,limited=0,standing=0;
  float floor=0;
  double elapsed_ms=0;
};

using Registry=std::shared_ptr<const native::NativeRenderRegistrySnapshot>;
using ReadDebrisMeshes=std::function<size_t(const native::NativeRenderEntry&,std::span<DebrisMesh>)>;

// One model pass owns one simulation. It only produces presentation snapshots,
// so no game object, collision mask, health value or shared net state changes.
class DebrisWorld {
 public:
  DebrisWorld();
  ~DebrisWorld();
  DebrisWorld(const DebrisWorld&)=delete;
  DebrisWorld& operator=(const DebrisWorld&)=delete;
  Registry Apply(const Registry& input,const ReadDebrisMeshes& read,std::span<const Blast> explosions,
                 const ReadBuildings& buildings={});
  void Reset();
  const DebrisFrameStats& stats() const noexcept;
 private:
  struct State;
  std::unique_ptr<State> state_;
};
} // namespace edf::physics
