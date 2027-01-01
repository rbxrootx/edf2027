#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace edf::wing {
// Unitless 100% charge. Rates use the soldier's 60 Hz simulation step,
// independent of rendering interpolation or an unlocked presentation rate.
struct Generator {
  // EDF 4.1 consumes 0.25 points of a 100 point core per powered step.
  // Normal generation continues even with both flight and a reload active.
  static constexpr float kBoostPerTick=.0025f;
  static constexpr float kRecoveryPerTick=.001f;
  static constexpr float kEmergencyPerTick=.002f;
  float energy=1.f;
  bool emergency=false, flying=false;
  // Debits are processed in equipment order. Preserve the unpaid fraction
  // of an expensive charge over as many emergency cycles as it needs.
  bool Charge(float price,float& paid) {
    if(emergency || !(price>=0) || !std::isfinite(price)) return false;
    const float draw=std::min(energy,std::max(0.f,price-paid));
    paid+=draw;
    energy-=draw;
    if(energy<=1.e-5f) { energy=0; emergency=true; flying=false; }
    if(paid+1.e-6f<price) return false;
    paid=0;
    return true;
  }
  void Step(bool held,bool allowed) {
    flying=false;
    if(emergency) {
      energy=std::min(1.f,energy+kEmergencyPerTick);
      if(energy>=1.f-1.e-5f) { emergency=false; energy=1.f; }
      return;
    }
    flying=held && allowed;
    const float spend=flying?kBoostPerTick:0.f;
    energy=std::clamp(energy+(kRecoveryPerTick-spend),0.f,1.f);
    if(energy<=1.e-5f) { energy=0; emergency=true; flying=false; }
  }
};

// EDF stores displacement per simulation step. Integrate forces in metres
// and seconds at 60 Hz, then let the soldier sweep the resulting velocity.
// A hit, a wall or a roof changes the next input velocity in the game, so no
// independent host-side position can drift out of collision.
struct Motion { float x=0,y=0,z=0; };
struct FlightInput {
  Motion velocity;
  float wish_x=0,wish_z=0;  // world-space analog stick, full deflection = 1
  float gravity=.006f, height=0;
  bool powered=false, launch=false;
};
struct FlightStep {
  Motion velocity;
  float bank_x=0,bank_z=0;
};
inline FlightStep Integrate(FlightInput in) {
  constexpr float dt=1.f/60.f;
  const float mag=std::hypot(in.wish_x,in.wish_z);
  if(!std::isfinite(mag) || !std::isfinite(in.gravity) || !std::isfinite(in.height) ||
     !std::isfinite(in.velocity.x) || !std::isfinite(in.velocity.y) || !std::isfinite(in.velocity.z) ||
     in.gravity<0 || in.gravity>.2f) return {in.velocity};
  const float inverse=1.f/std::max(mag,1.f);
  const float x=in.wish_x*inverse,z=in.wish_z*inverse;
  const float speed=std::hypot(in.velocity.x,in.velocity.z)/dt;
  const float gravity=in.gravity/(dt*dt);
  const float vx=in.velocity.x/dt,vz=in.velocity.z/dt;
  float vy=in.velocity.y/dt;
  const float axis=std::min(mag,1.f);
  // Unpowered flight retains momentum, with gentle banking and aerodynamic
  // drag. A powered turn is acceleration-limited rather than an instant yaw.
  const float target=in.powered?21.f:12.f;
  const float gain=in.powered?4.2f:1.15f*axis;
  const float force=in.powered?33.f:8.5f;
  float ax=(target*x-vx)*gain,az=(target*z-vz)*gain;
  const float length=std::hypot(ax,az);
  const float ratio=force/std::max(force,length);
  ax*=ratio; az*=ratio;
  const float drag=std::min(3.f,(in.powered?.005f:.020f)*speed);
  const float lateral=std::hypot(ax,az);
  if(in.launch) vy=std::max(2.1f,vy);
  // The nozzles vector into a turn. Preserve enough lift to arrest a dive
  // while allowing forward thrust to trade altitude for horizontal speed.
  const float up=in.powered?std::sqrt(std::max(0.f,56.f*56.f-lateral*lateral)):0.f;
  const float ceiling=std::clamp((185.f-in.height)*.08f,0.f,1.f);
  const float lift=in.powered?0.f:std::min(gravity*.45f,.023f*speed*speed);
  const float terminal=in.powered?14.5f-2.f*axis:22.f;
  const float resistance=(vy>=0 && in.powered)?std::max(0.f,up-gravity)/(terminal*terminal):gravity/(22.f*22.f);
  float ay=up*ceiling-gravity+lift-vy*std::abs(vy)*resistance;
  // A soft ceiling avoids oscillation where the camera reaches its limit.
  if(in.height>180.f && vy>0) ay-=vy*2.5f;
  const float next_y=std::clamp(vy+ay*dt,-28.f,18.f);
  return {{(vx+(ax-drag*vx)*dt)*dt,next_y*dt,(vz+(az-drag*vz)*dt)*dt},
          ax/33.f,az/33.f};
}
// The game's Ranger locomotion lerps the current velocity toward the walk
// vector just before sweeping. Supply the inverse of that blend so ordinary
// sliding and the player's velocity survive, including a change of heading.
inline float BeforeWalkBlend(float velocity,float walk,float blend) {
  if(!std::isfinite(velocity) || !std::isfinite(walk) || !std::isfinite(blend) ||
     blend<0 || blend>=.9f) return velocity;
  return (velocity-blend*walk)/(1.f-blend);
}
} // namespace edf::wing
