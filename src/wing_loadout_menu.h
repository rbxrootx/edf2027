#pragma once
#include "operations_screen.h"
#include "wing_diver.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <string>
#include <vector>

namespace edf::front {

// Hold the immutable catalog while the player is browsing it. Index lists
// contain no guest addresses. A scan may finish between two UI updates.
struct LoadoutMenu {
  using Weapon=wing::WeaponInfo;
  std::shared_ptr<const std::vector<Weapon>> catalog;
  std::array<std::vector<size_t>,8> groups;
  unsigned slot=0,group=0;
  uint32_t candidate=0;

  const Weapon* Find(uint32_t id) const {
    if(!catalog) return nullptr;
    auto it=std::find_if(catalog->begin(),catalog->end(),[&](const auto& w){return w.id==id;});
    return it==catalog->end()?nullptr:&*it;
  }
  const Weapon* At(unsigned i) const {
    return i<groups[group].size()?&(*catalog)[groups[group][i]]:nullptr;
  }
  unsigned Count() const {return std::max(1u,unsigned(groups[group].size()));}
  unsigned Focus(uint32_t id) {
    if(auto* w=Find(id);w && w->category<groups.size()) {
      group=w->category;
      for(unsigned i=0;i<groups[group].size();++i) if(At(i)->id==id) return i;
    }
    return 0;
  }
  unsigned Turn(bool right) {
    for(unsigned step=0;step<groups.size();++step) {
      group=(group+(right?1u:7u))%groups.size();
      if(!groups[group].empty()) break;
    }
    const auto id=wing::DisplayedEquipment()[slot];
    if(auto* w=Find(id);w && w->category==group) return Focus(id);
    return 0;
  }
  void Refresh(Page page,unsigned& index) {
    if(page!=Page::kWingSlots && page!=Page::kWingWeapons && page!=Page::kWingEquip) return;
    auto next=wing::Arsenal();
    if(catalog==next) return;
    const auto* previous=At(index);
    const auto id=previous?previous->id:wing::DisplayedEquipment()[slot];
    catalog=std::move(next);
    for(auto& list:groups) list.clear();
    if(catalog) {
      for(size_t i=0;i<catalog->size();++i) {
        const auto& entry=(*catalog)[i];
        if(entry.category<groups.size() && groups[entry.category].size()<4096)
          groups[entry.category].push_back(i);
      }
      for(auto& list:groups) std::stable_sort(list.begin(),list.end(),[&](auto a,auto b) {
        return (*catalog)[a].level<(*catalog)[b].level;
      });
    }
    if(page==Page::kWingWeapons) index=Focus(id);
  }

  void Label(Screen& v,unsigned index,bool locked) const {
    const auto ids=wing::DisplayedEquipment();
    const Weapon* w=nullptr;
    auto& rows=v.choices;
    v.art=Backdrop::kSkyline;
    v.slot=slot;
    v.group=group;
    if(v.page==Page::kWingSlots) {
      v.slot=index;
      v.title="Wing Diver Equipment";
      for(unsigned i=0;i<2;++i)
        rows[i]={Icon::kWeapon,wing::WeaponName(i),std::format("Select a weapon for slot {}.",i+1)};
      w=Find(ids[index]);
      if(w) v.group=w->category;
    } else if(v.page==Page::kWingWeapons) {
      const auto& list=groups[group];
      v.title=wing::CategoryName(group);
      v.total=unsigned(list.size());
      if(list.empty()) {
        v.count=1;
        v.disabled[0]=true;
        rows[0]={Icon::kWeapon,wing::Loading()?"Reading weapons...":"No weapons found",
                 "Use Left or Right to change category."};
      } else {
        v.count=std::min(v.total,6u);
        v.first=index>=3?std::min(index-3,v.total-v.count):0;
        v.selected=index-v.first;
        for(unsigned i=0;i<v.count;++i) {
          const auto& item=*At(v.first+i);
          if(item.id==ids[slot]) v.checked=int(i);
          rows[i]={Icon::kWeapon,item.name,
                   item.id==ids[slot]?"Currently equipped.":"Select to review this weapon before equipping it."};
        }
        w=At(index);
      }
    } else {
      v.title="Change Weapon";
      w=Find(candidate);
      rows[0]={Icon::kCheck,"Equip",std::format("Replace {} in slot {}?",wing::WeaponName(slot),slot+1)};
      rows[1]={Icon::kLeave,"Cancel","Keep the current loadout."};
      v.disabled[0]=!w || locked;
    }
    if(locked) v.message="Leave the mission and disconnect to change weapons.";
    if(!w) return;
    v.info=w->name;
    v.category=wing::CategoryName(w->category);
    if(std::isfinite(w->energy) && w->energy>=0) v.energy_cost=std::clamp(w->energy/100.f,0.f,1.f);
    // Show only the attributes read from the installed game or provided
    // by the playable fallback. Keep unavailable numeric fields explicit.
    auto decimal=[](float value,const char* unit="")->std::string {
      if(!std::isfinite(value) || value<0) return "-";
      return std::format("{:.1f}{}",value,unit);
    };
    v.stats={std::format("LV {:02}",w->level),std::to_string(w->capacity),
             decimal(w->damage),decimal(w->reload," s"),std::to_string(w->shots),
             decimal(w->rate," / s"),decimal(w->range," m"),decimal(w->energy,"%")};
  }
};

}  // namespace edf::front
