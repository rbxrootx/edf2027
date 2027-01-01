#include "wing_diver.h"
#include "wing_diver_logic.h"
#include "manual_reload_logic.h"
#include "console/console_guest.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <atomic>
#include <array>
#include <chrono>
#include <mutex>

REXCVAR_DEFINE_BOOL(edf_wing_diver,false,"EDF2027/Gameplay","Deploy as a Wing Diver with a shared plasma generator");
REXCVAR_DEFINE_BOOL(edf_wing_trace,false,"EDF2027/Diagnostics","Sample Wing Diver flight and weapon state");

namespace edf::wing {
namespace {
using edf::console::GuestMemory;
using Clock=std::chrono::steady_clock;
constexpr uint32_t kTick=0x8257c304;
constexpr uint32_t kGravity=0x82000000+17888;
constexpr uint32_t kVelocity=1360, kTarget=1376, kGroundTime=1464;
constexpr uint32_t kJumpHeld=950, kJumpPressed=951, kAccumulated=1440;
struct Slot {
  uint32_t record=0;
  bool configured=false;
  int remaining=0;
  float paid=0;
};
struct Suit {
  uint32_t player=0, last=0;
  uint32_t frames=0;
  Slot slots[2]{};
  std::array<WeaponInfo,2> gear;
  Generator generator;
  bool airborne=false, charge_allowed=false;
  float ground=0;
};
struct Display {
  Pose pose;
  Hud hud;
  Clock::time_point stamp{};
};
std::atomic<bool> remote{false};
std::mutex present;
std::array<Display,2> snapshots;
std::array<Suit,2> suits;
struct Correction {
  uint32_t player=0;
  float energy=0;
  bool emergency=false;
};
std::array<Correction,2> corrections;

int Index(const GuestMemory& m,uint32_t p) {
  if(!GuestMemory::Heap(p,2000) || m.U32(p)!=reload::kPlayerObjectVtable) return -1;
  const auto index=m.U32(p+reload::kSoldierPlayer);
  return index<2?int(index):-1;
}
bool Enabled(int seat) { return seat==0?Selected():remote.load(std::memory_order_relaxed); }
bool ClearForFlight(const GuestMemory& m, uint32_t p) {
  return !m.U8(p+reload::kSoldierInputDisabled) && !m.U32(p+reload::kSoldierVehicle) &&
    !m.U32(p+reload::kSoldierStatus) && m.F32(p+592)>0;
}

// clWeapon01's constructor (820E1B60) stores these values in the live
// soldier's own records. Leave the save, equipment unlocks, sound handles,
// resource pointers, class factories and damage dispatch in the game.
void Configure(const GuestMemory& m,uint32_t a,const WeaponInfo& spec) {
  const auto reload=std::max(1,spec.reload_ticks);
  m.W32(a+384,reload); m.W32(a+388,reload);
  m.W32(a+420,spec.shots); m.W32(a+436,std::max(1,spec.interval));
  m.W32(a+444,1); m.W32(a+452,0);
  m.WF32(a+464,std::max(spec.inaccuracy,spec.spread*.5f)); m.WF32(a+468,spec.recoil);
  m.WF32(a+472,spec.range);
  m.W32(a+800,spec.capacity); m.W32(a+804,spec.capacity);
  m.WF32(a+808,spec.damage);
  for(unsigned c=0;c<4;++c) m.WF32(a+928+c*4,spec.color[c]);
  m.WF32(a+944,spec.speed); m.WF32(a+948,spec.size);
  m.WF32(a+952,spec.damage); m.WF32(a+956,spec.explosion);
  m.W32(a+968,spec.lifetime);
}
void UpdateWeapons(const GuestMemory& m, uint32_t p, Suit& suit) {
  const auto start=m.U32(p+reload::kSoldierWeapons),count=m.U32(p+reload::kSoldierWeaponCount);
  if(!count || count>16 || !GuestMemory::Heap(start,count*reload::kWeaponStride)) return;
  for(unsigned i=0;i<std::min(count,2u);++i) {
    auto& slot=suit.slots[i];
    const auto a=start+i*reload::kWeaponStride;
    if(!m.U8(a+reload::kWeaponConstructed)) { slot={}; continue; }
    const auto& spec=suit.gear[i];
    if(slot.record!=a || (slot.configured && m.U32(a+800)!=unsigned(spec.capacity))) {
      const auto kind=m.U32(a+160);
      slot={a};
      if(REXCVAR_GET(edf_wing_trace))
        REXLOG_INFO("Wing source: slot={} kind={} icon={} capacity={} projectiles={} interval={} alt={} spread={} recoil={} range={} speed={} size={} damage={} explosion={} life={}",i,kind,
          m.U32(a+164),m.U32(a+800),m.U32(a+420),m.U32(a+436),m.U32(a+452),m.F32(a+464),
          m.F32(a+468),m.F32(a+472),m.F32(a+944),m.F32(a+948),m.F32(a+952),m.F32(a+956),m.U32(a+968));
      // Direct fire and launchers are valid in either slot. Only touch a
      // grenade record for a thrown skill. Never touch placed equipment.
      if(kind<=1 || (kind==2 && spec.thrown) ||
         (kind==3 && spec.projectile==content::Projectile::Cluster)) {
        Configure(m,a,spec);
        slot.configured=true;
      }
    }
    if(!slot.configured) continue;
    const auto ammo=int(m.U32(a+804));
    slot.remaining=std::clamp(ammo,0,spec.capacity);
    if(ammo>0) { slot.paid=0; continue; }
    const auto interval=uint32_t(std::max(1,spec.reload_ticks));
    const auto timer=std::min(m.U32(a+388),interval);
    const float price=spec.energy*.01f/float(interval);
    // clWeapon01 (820E2C38) decrements *after* testing the old timer.
    // Holding at N+1 gives an unchanged N. Zero refills on this update.
    if(!suit.charge_allowed || !suit.generator.Charge(price,slot.paid))
      m.W32(a+388,timer+1u);
    else if(timer<=1)
      m.W32(a+388,0);
  }
}
} // namespace

bool Selected() { return REXCVAR_GET(edf_wing_diver); }
bool ActiveSeat(unsigned seat) { return seat<2 && Enabled(int(seat)); }
std::array<uint16_t,2> NativeWeapons(unsigned seat) {
  // WeaponTable.Sgo indices. The game creates matching projectile, sound,
  // secondary-fire and particle objects before the numeric balance is applied.
  const auto weapons=Deployment(seat);
  const auto base=[](const WeaponInfo& w)->uint16_t {
    if(w.thrown) return 101;  // timed hand grenade
    switch(w.projectile) {
      case content::Projectile::Plasma: return 70; // plasma impact
      case content::Projectile::Homing: return 87; // multi-target guidance
      case content::Projectile::Cluster: return 113;
      case content::Projectile::Beam: return 0;
      default: return 52; // instantaneous laser
    }
  };
  return {base(weapons[0]),base(weapons[1])};
}
void Select(bool enabled) {
  rex::cvar::SetFlagByName("edf_wing_diver",enabled?"true":"false");
  if(!enabled) { std::lock_guard lock(present); snapshots[0]={}; }
}
void SelectRemote(bool enabled) {
  if(remote.exchange(enabled) && !enabled) { std::lock_guard lock(present); snapshots[1]={}; }
}
bool ReconcileEnergy(unsigned seat,float energy,bool emergency) {
  if(seat>=snapshots.size() || !std::isfinite(energy) || energy<0 || energy>1) return false;
  std::lock_guard lock(present);
  const auto& d=snapshots[seat];
  if(!d.hud.active || !d.pose.object || Clock::now()-d.stamp>std::chrono::milliseconds(400)) return false;
  if(emergency==d.hud.emergency && std::abs(d.hud.energy-energy)<=.04f) {
    corrections[seat]={};
    return false;
  }
  corrections[seat]={d.pose.object,energy,emergency};
  return true;
}
Hud ReadHud() { return ReadSuit(0); }
Hud ReadSuit(unsigned seat) {
  if(seat>=snapshots.size()) return {};
  std::lock_guard lock(present);
  const auto& d=snapshots[seat];
  return Clock::now()-d.stamp<std::chrono::milliseconds(300)?d.hud:Hud{};
}
Pose ReadPose(unsigned seat) {
  if(seat>=snapshots.size()) return {};
  std::lock_guard lock(present);
  const auto& d=snapshots[seat];
  return Clock::now()-d.stamp<std::chrono::milliseconds(400)?d.pose:Pose{};
}
void BeforeMovement(uint8_t* base,uint32_t p) {
  const GuestMemory m(base);
  const int seat=Index(m,p);
  if(seat<0) return;
  auto& suit=suits[seat];
  if(!Enabled(seat)) {
    if(suit.player) suit={};
    return;
  }
  const auto now=m.U32(kTick);
  if(suit.player!=p || now-suit.last>240) {
    suit={};
    suit.player=p;
    suit.gear=Deployment(seat);
    REXLOG_INFO("Wing equipment: seat={} {} ({}) / {} ({})",seat,suit.gear[0].name,suit.gear[0].capacity,
                suit.gear[1].name,suit.gear[1].capacity);
    std::lock_guard lock(present);
    corrections[seat]={};
    REXLOG_INFO("Wing Diver: deployed on seat {} at tick {}, gravity={:.5f}",seat,now,m.F32(kGravity));
  }
  {
    std::lock_guard lock(present);
    auto& correction=corrections[seat];
    if(correction.player==p) {
      suit.generator.energy=correction.energy;
      suit.generator.emergency=correction.emergency;
      correction={};
    }
  }
  suit.last=now;
  ++suit.frames;
  const bool ready=ClearForFlight(m,p);
  const bool jump=m.U8(p+kJumpHeld)!=0 || m.U8(p+kJumpPressed)!=0;
  suit.charge_allowed=!suit.generator.emergency;
  suit.generator.Step(jump,ready);
  if(!ready) { suit.airborne=false; return; }
  // Consume the edge that otherwise starts a Ranger roll (820DBD80).
  if(jump) m.W8(p+kJumpPressed,0);
  const bool powered=suit.generator.flying;
  const float y=m.F32(p+kAccumulated+4);
  const Motion v{m.F32(p+kVelocity),m.F32(p+kVelocity+4),m.F32(p+kVelocity+8)};
  const bool landed=m.U32(p+kGroundTime)>0 && v.y<=.0001f;
  if(landed) { suit.airborne=false; suit.ground=y; }
  const bool launch=powered && !suit.airborne;
  if(launch) suit.ground=y;
  suit.airborne|=powered;
  if(!suit.airborne) return;
  const float wx=m.F32(p+kTarget),wz=m.F32(p+kTarget+8);
  const float gravity=m.F32(kGravity),blend=m.F32(0x820021f0);
  const auto step=Integrate({v,wx*12.f,wz*12.f,gravity,y-suit.ground,powered,launch});
  m.WF32(p+kVelocity,BeforeWalkBlend(step.velocity.x,wx,blend));
  m.WF32(p+kVelocity+8,BeforeWalkBlend(step.velocity.z,wz,blend));
  // Gravity is subtracted once by the original soldier step.
  m.WF32(p+kVelocity+4,step.velocity.y+gravity);
}
void BeforeWeapons(uint8_t* base,uint32_t p) {
  const GuestMemory m(base);
  const int seat=Index(m,p);
  if(seat<0 || !Enabled(seat)) return;
  auto& suit=suits[seat];
  if(suit.player!=p || m.U32(p+reload::kSoldierStatus)==2 || m.U32(p+reload::kSoldierVehicle)) return;
  UpdateWeapons(m,p,suit);
  // Manual reload can empty a magazine between the movement and weapon
  // calls. Publish the new charge and ammo in the same simulation step.
  std::lock_guard lock(present);
  auto& hud=snapshots[seat].hud;
  hud.energy=suit.generator.energy;
  hud.emergency=suit.generator.emergency;
  hud.flying=suit.generator.flying;
  const auto i=m.U32(p+reload::kSoldierWeaponIndex);
  hud.slot=i<2?uint8_t(i):uint8_t(0xff);
  if(i<2 && suit.slots[i].configured) {
    hud.weapon=suit.gear[i].name;
    hud.ammo=suit.slots[i].remaining;
    hud.capacity=suit.gear[i].capacity;
  }
}
void AfterMovement(uint8_t* base,uint32_t p) {
  const GuestMemory m(base);
  const int seat=Index(m,p);
  if(seat<0) return;
  auto& suit=suits[seat];
  if(p!=suit.player || !p || !Enabled(seat)) return;
  const auto i=m.U32(p+reload::kSoldierWeaponIndex);
  const auto& g=suit.generator;
  Display d;
  d.pose={p,suit.last,m.F32(p+272),m.F32(p+276),m.F32(p+280),m.F32(p+1300),m.F32(p+1296),
    m.F32(p+kVelocity),m.F32(p+kVelocity+4),m.F32(p+kVelocity+8),g.flying,suit.airborne};
  d.hud={ClearForFlight(m,p),g.flying,g.emergency,g.energy};
  d.hud.slot=i<2?uint8_t(i):uint8_t(0xff);
  if(i<2 && suit.slots[i].configured) {
    d.hud.weapon=suit.gear[i].name;
    d.hud.ammo=suit.slots[i].remaining;
    d.hud.capacity=suit.gear[i].capacity;
  }
  if(REXCVAR_GET(edf_wing_trace) && (suit.frames<=4 || suit.frames%30==0))
    REXLOG_INFO("Wing: seat={} tick={} pos={:.2f},{:.2f},{:.2f} v={:.3f},{:.3f},{:.3f} wish={:.3f},{:.3f} yaw={:.3f} pitch={:.3f} blend={:.3f} input={}/{} flight={} ground={} energy={:.3f} emergency={} slot={} ammo={}/{}",
      seat,suit.last,d.pose.x,d.pose.y,d.pose.z,d.pose.vx,d.pose.vy,d.pose.vz,m.F32(p+kTarget),m.F32(p+kTarget+8),d.pose.yaw,d.pose.pitch,m.F32(0x820021f0),m.U8(p+kJumpHeld),m.U8(p+kJumpPressed),
      g.flying,m.U32(p+kGroundTime),g.energy,g.emergency,i,d.hud.ammo,d.hud.capacity);
  d.stamp=Clock::now();
  std::lock_guard lock(present);
  snapshots[seat]=std::move(d);
}
} // namespace edf::wing
