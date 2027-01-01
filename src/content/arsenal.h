#pragma once
#include "local_catalog.h"
#include <stop_token>

namespace edf::content {
enum class Projectile : uint8_t { Laser, Beam, Lightning, Plasma, Homing, Cluster, Pulse };
struct WeaponInfo {
  uint32_t id=0, category=0;
  std::string name;
  int capacity=1, level=0, shots=1;
  float damage=0, range=0, energy=0, reload=0, rate=0;
  Projectile projectile=Projectile::Laser;
  int interval=1, lifetime=1, reload_ticks=1;
  float size=0, speed=0, explosion=0, gravity=0, inaccuracy=0, spread=0, recoil=0;
  float lock_range=0;
  bool penetrating=false, thrown=false;
  std::array<float,4> color{1.f,1.f,1.f,1.f};
  std::string model,muzzle,muzzle_texture;
};
constexpr uint32_t ItemId(std::string_view name) {
  uint32_t h=2166136261u;
  for(unsigned char c:name) h=(h^c)*16777619u;
  return h;
}
inline constexpr std::array<uint32_t,2> kDefaultWeapons={ItemId("pRapier01"),ItemId("pPlasmaLauncher01")};
struct WeaponTable {
  std::vector<WeaponInfo> items;
  size_t records=0, expected=0, ambiguous=0, skipped=0;
  uint32_t version=0;
};
std::vector<WeaponInfo> StarterWeapons();
WeaponTable ReadWingWeapons(const Catalog& catalog,std::stop_token stop={});
uint32_t ArsenalFingerprint(std::span<const WeaponInfo> items);
} // namespace edf::content
