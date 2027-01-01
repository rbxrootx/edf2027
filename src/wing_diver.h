#pragma once
#include "content/arsenal.h"
#include "content/scene_data.h"
#include <cstdint>
#include <memory>
#include <thread>
#include <string>
#include <string_view>

namespace edf::wing {
struct Hud {
  bool active=false, flying=false, emergency=false;
  float energy=1.f;
  uint8_t slot=0xff;
  int ammo=0, capacity=0;
  std::string weapon;
};
using WeaponInfo=edf::content::WeaponInfo;
using LoadoutIds=std::array<uint32_t,2>;
struct ModelAsset {
  edf::content::ModelInfo layout;
  std::vector<uint8_t> bytes;
  std::vector<uint8_t> motion_bytes;
  // Same order as layout.textures. Entries are decoded DDS bytes from the
  // mounted resource group, with an empty entry for an unavailable texture.
  std::vector<std::vector<uint8_t>> textures;
};
std::shared_ptr<const ModelAsset> LoadedModel();
std::shared_ptr<const edf::content::Catalog> MountedCatalog();
std::jthread StartArsenal();
std::shared_ptr<const std::vector<WeaponInfo>> Arsenal();
std::string_view CategoryName(unsigned index);
std::string WeaponName(unsigned slot);
bool Loading();
std::array<WeaponInfo,2> Deployment(unsigned seat);
bool Equip(unsigned slot,uint32_t id);
void EquipRemote(LoadoutIds ids);
LoadoutIds Equipped();           // Zero denotes each slot's default on the wire.
LoadoutIds DisplayedEquipment(); // Always resolved against the available items.
inline constexpr LoadoutIds DefaultEquipment() { return edf::content::kDefaultWeapons; }
uint32_t ArsenalVersion();
Hud ReadSuit(unsigned seat);
bool ReconcileEnergy(unsigned seat,float energy,bool emergency);
bool Selected();
bool ActiveSeat(unsigned seat);
std::array<uint16_t,2> NativeWeapons(unsigned seat);
void Select(bool enabled);
void SelectRemote(bool enabled);
Hud ReadHud();
struct Pose {
  uint32_t object=0, tick=0;
  float x=0, y=0, z=0, yaw=0, pitch=0;
  float vx=0, vy=0, vz=0;
  bool thrust=false, airborne=false;
};
Pose ReadPose(unsigned seat);

// Called by the existing on-foot soldier hooks. No guest pointers escape
// these calls or cross into the presentation or network threads.
void BeforeMovement(uint8_t* base, uint32_t soldier);
void BeforeWeapons(uint8_t* base, uint32_t soldier);
void AfterMovement(uint8_t* base, uint32_t soldier);
} // namespace edf::wing
