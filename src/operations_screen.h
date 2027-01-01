#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rex::ui {
class ImGuiDrawer;
class ImmediateDrawer;
}

namespace edf::front {
enum class Page {
  kPlay, kCoop, kOnline, kHost, kJoin, kLobby, kTools, kMap, kGraphics, kClass,
  kHeadquarters, kMission, kDifficulty, kEquipment, kWeapons, kLoading, kTitle,
  kPause, kSettings, kConfirm, kStart, kHud, kPlayerSettings, kResults,
  kWingSlots, kWingWeapons, kWingEquip, kStorage, kVersus, kDefeat, kNotice, kDeploying
};
enum class Backdrop { kCampaign, kSquad, kStreet, kSkyline, kCount };
enum class Icon { kAim, kSquad, kMap, kDisplay, kGlobe, kSplit, kPlus, kArrow, kCopy, kLeave,
                  kCheck, kStorage, kGear, kWeapon, kMedal, kWings, kTrooper };

struct Choice {
  Icon icon{};
  std::string label, hint, value;
};
struct CombatHud {
  int hp=0, max_hp=0, ammo=0, capacity=0;
  std::string weapon, rounds;
  float energy=0;
  bool wing=false, flying=false, emergency=false;
  std::string ally, ally_class;
  int ally_hp=-1, ally_max=0;
};
struct Screen {
  Page page{};
  Backdrop art{};
  std::string category, title;
  std::array<Choice,8> choices;
  unsigned count=2, selected=0;
  int checked=-1, checked_alt=-1;
  std::string status, detail, message;
  bool connected=false, wing=false, interactive=true;
  uint16_t host_mission=0;
  // The window is an opaque identity for mouse routing, never dereferenced
  // by the presentation thread. The rest of the snapshot owns its strings.
  uint32_t window=0;
  unsigned first=0, total=0, group=0, mission_index=0, slot=0;
  float energy_cost=-1;
  std::array<bool,8> disabled{};
  std::array<std::string,8> stats{};
  std::array<std::string,7> categories{};
  std::string info, mission;
  std::vector<std::string> rewards;
  CombatHud hud{};
};

inline std::atomic<bool> installed{false};
// One UI-thread request. Include the page so that a queued click cannot
// activate a button on the next screen. The engine owns page transitions.
inline std::atomic<int> menu_pointer{-1};
enum class Action : uint8_t { Focus, Accept, Cancel, Left, Right, Extra, Up, Down };
constexpr int Pointer(Page page, unsigned index, Action action, unsigned group=0) {
  return (int(group&7)<<24) | (int(page)<<16) | (int(action)<<12) | int(index&4095);
}
void RetailPointer(const Screen& screen,unsigned row,Action action);
void RetailEndFrame(uint8_t* base);
void RetailLoading(uint8_t* base);
void InstallScreen(rex::ui::ImGuiDrawer* drawer, rex::ui::ImmediateDrawer* backend);
void ReadArt(const std::filesystem::path& root);
void PublishScreen(Screen frame);
void MarkVisible(bool shown);
}  // namespace edf::front
