#include "arsenal.h"
#include "parameters.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

namespace edf::content {
namespace {
using Name=std::array<std::string,3>;
using Definitions=std::map<Name,std::vector<WeaponInfo>>;
struct Item { std::string identifier; int category=-1, level=0; };

bool IsEquipment(Field v) {
  if(v.type()!=0 || v.size()==0 || v.size()>8192) return false;
  auto first=v.Child(0);
  if(first.type()!=0 || first.size()<5 || first.Child(1).type()!=3) return false;
  const auto path=first.Child(1).Text();
  return path.starts_with("app:/weapon/") && path.ends_with(".sgo");
}
std::vector<Item> Equipment(Field v) {
  std::vector<Item> out(v.size());
  for(size_t i=0;i<out.size();++i) {
    auto row=v.Child(i);
    const float category=row.Child(2).Number().value_or(-1);
    if(category<10 || category>=18 || std::trunc(category)!=category) continue;
    auto id=row.Child(0).Text(128);
    if(id.empty() || row.Child(1).Text()!="app:/weapon/"+id+".sgo") continue;
    const auto level=std::clamp(row.Child(4).Number().value_or(0),0.f,40.f);
    out[i]={std::move(id),int(category)-10,int(std::round(level*25.f))};
  }
  return out;
}
std::vector<Name> Labels(Field v) {
  if(v.type()!=0 || !v.size() || v.size()>8192) return {};
  std::vector<Name> out(v.size());
  for(size_t i=0;i<out.size();++i) {
    auto row=v.Child(i);
    if(row.type()!=0 || row.size()!=6) return {};
    for(size_t lang=0;lang<3;++lang) out[i][lang]=row.Child(lang*2).Text(128);
  }
  return out;
}

void ParseWeapon(const Parameters& p,Definitions& definitions) {
  auto localized=p.Get("name");
  if(localized.type()!=0 || localized.size()!=3) return;
  Name names;
  for(size_t i=0;i<names.size();++i) names[i]=localized.Child(i).Text(128);
  if(names[1].empty()) return;
  WeaponInfo w;
  w.name=names[1];
  const auto type=p.Get("AmmoClass").Text();
  if(type=="LaserBullet01") w.projectile=Projectile::Laser;
  else if(type=="LaserBullet03") w.projectile=Projectile::Pulse;
  else if(type=="BeamBullet01") w.projectile=Projectile::Beam;
  else if(type=="LightningBullet01") w.projectile=Projectile::Lightning;
  else if(type=="PlasmaBullet01") w.projectile=Projectile::Plasma;
  else if(type=="HomingLaserBullet01") w.projectile=Projectile::Homing;
  else if(type=="ClusterBullet01") w.projectile=Projectile::Cluster;
  else return;
  auto field=[&](std::string_view key, float lower,float upper) ->float {
    auto n=p.Get(key).Number();
    if(!n || *n<lower || *n>upper) throw std::runtime_error("unsupported weapon parameter");
    return *n;
  };
  w.capacity=int(field("AmmoCount",1,10000));
  w.lifetime=int(field("AmmoAlive",1,7200));
  w.shots=int(field("FireCount",1,64));
  w.interval=int(field("FireInterval",0,600));
  w.reload_ticks=int(field("ReloadTime",0,7200));
  w.damage=field("AmmoDamage",0,1000000);
  w.range=field("Range",0,20000);
  w.energy=field("EnergyChargeRequire",0,1000);
  w.explosion=field("AmmoExplosion",0,100);
  w.speed=field("AmmoSpeed",0,120);
  w.size=field("AmmoSize",0,16);
  w.gravity=field("AmmoGravityFactor",0,12);
  w.inaccuracy=field("FireAccuracy",0,4);
  w.spread=field("FireSpreadWidth",0,6.3f);
  w.recoil=field("FireRecoil",0,4);
  w.lock_range=field("LockonRange",0,10000);
  w.penetrating=p.Get("AmmoIsPenetration").Number().value_or(0)!=0;
  w.thrown=p.Get("xgs_scene_object_class").Text()=="Weapon_Throw";
  auto color=p.Get("AmmoColor");
  for(size_t i=0;i<4;++i)
    w.color[i]=std::clamp(color.Child(i).Number().value_or(1.f),0.f,16.f);
  w.reload=w.reload_ticks/60.f;
  w.rate=60.f/float(std::max({1,w.interval,w.capacity==1?w.reload_ticks:0}));
  w.model=p.Get("animation_model").Child(0).Child(1).Text(128);
  w.muzzle=p.Get("MuzzleFlash").Text(128);
  const auto texture=p.Get("MuzzleFlash_CustomParameter").Child(0).Text(128);
  if(texture.ends_with(".dds")) w.muzzle_texture=texture;
  definitions[std::move(names)].push_back(std::move(w));
}
} // namespace

// These starting values remain available if no external data is mounted.
// They use the same numerical balance as the two default equipment rows.
std::vector<WeaponInfo> StarterWeapons() {
  WeaponInfo a,b;
  a.id=kDefaultWeapons[0]; a.category=0; a.name="Rapier"; a.capacity=500;
  a.shots=6; a.damage=1; a.range=30; a.energy=25; a.reload=.5f; a.rate=60;
  a.interval=1; a.lifetime=3; a.reload_ticks=30; a.size=.07f; a.speed=10;
  a.inaccuracy=.6f; a.recoil=.05f; a.color={2.f,.4f,.4f,.5f};
  b.id=kDefaultWeapons[1]; b.category=5; b.name="E1 Plasma Launcher"; b.capacity=1;
  b.shots=1; b.damage=90; b.range=1800; b.energy=16; b.reload=1; b.rate=1;
  b.projectile=Projectile::Plasma; b.interval=0; b.lifetime=1200; b.reload_ticks=60;
  b.size=1.5f; b.speed=1.5f; b.explosion=10; b.gravity=.25f; b.inaccuracy=.05f;
  b.recoil=.3f; b.color={.23f,.23f,1.f,.5f};
  return {a,b};
}

uint32_t ArsenalFingerprint(std::span<const WeaponInfo> items) {
  // Only game behavior influences co-op compatibility. No source paths,
  // localized strings, resource offsets or image data go on the wire.
  uint32_t h=ItemId("EDF:Wing:2");
  auto mix=[&](uint32_t v){ h=(h^v)*16777619u; };
  for(const auto& w:items) {
    for(auto u : {w.id,w.category,uint32_t(w.projectile),uint32_t(w.capacity),uint32_t(w.shots),
                  uint32_t(w.interval),uint32_t(w.lifetime),uint32_t(w.reload_ticks),
                  uint32_t(w.thrown),uint32_t(w.penetrating)}) mix(u);
    for(auto f : {w.damage,w.range,w.energy,w.speed,w.explosion,w.gravity,w.size,w.recoil,
                  w.inaccuracy,w.spread,w.lock_range}) mix(std::bit_cast<uint32_t>(f));
  }
  return h?h:1;
}

WeaponTable ReadWingWeapons(const Catalog& catalog,std::stop_token stop) {
  WeaponTable table;
  std::vector<Item> entries;
  std::map<size_t,std::vector<Name>> texts;
  Definitions definitions;
  size_t visited=0, scanned=0;
  for(const auto& record:catalog.records) {
    if(stop.stop_requested()) return {};
    if(record.kind!=Kind::Parameters || record.bytes>4u<<20) continue;
    if(++visited>16384 || (scanned+=record.bytes)>256u<<20)
      throw std::runtime_error("parameter scan budget exceeded");
    try {
      const auto data=catalog.Read(record,4u<<20);
      Parameters p(data);
      if(p.names()>512) continue;
      if(p.Get("AmmoCount").valid()) {
        ++table.records;
        ParseWeapon(p,definitions);
      } else if(auto v=p.Get("table");IsEquipment(v)) {
        auto rows=Equipment(v);
        if(rows.size()>entries.size()) entries=std::move(rows);
      } else if(auto v=p.Get("text_table");v.valid()) {
        auto list=Labels(v);
        if(!list.empty()) texts.emplace(list.size(),std::move(list));
      }
    } catch(const std::runtime_error&) { ++table.skipped; }
  }
  auto labels=texts.find(entries.size());
  if(labels==texts.end()) return table;
  std::set<uint32_t> ids;
  for(size_t i=0;i<entries.size();++i) {
    const auto& entry=entries[i];
    if(entry.category<0) continue;
    ++table.expected;
    // English alone confuses several NPC and player variants. All three
    // localized identifiers must describe the same row in the same order.
    auto match=definitions.find(labels->second[i]);
    if(match==definitions.end()) continue;
    if(match->second.size()!=1) { ++table.ambiguous; continue; }
    auto w=match->second.front();
    w.id=ItemId(entry.identifier); w.category=uint32_t(entry.category); w.level=entry.level;
    if(!w.id || !ids.emplace(w.id).second) throw std::runtime_error("duplicate equipment ID");
    table.items.push_back(std::move(w));
  }
  if(!table.items.empty()) table.version=ArsenalFingerprint(table.items);
  return table;
}
} // namespace edf::content
