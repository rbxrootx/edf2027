#include "wing_diver_logic.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace edf::wing;

static void Check(bool ok, const char* reason) {
  if(!ok) throw std::runtime_error(reason);
}

int main() {
  Generator g;
  for(int i=0;i<60;i++) g.Step(true,false);
  Check(!g.flying && g.energy==1 && !g.emergency,"disabled input used energy");
  for(int i=0;i<666;++i) g.Step(true,true);
  Check(g.flying && !g.emergency && g.energy>0 && g.energy<.005f,"boost did not last");
  g.Step(true,true);
  Check(!g.flying && g.emergency && g.energy==0,"empty suit must stop boosting");
  float paid=0;
  for(int i=0;i<499;++i) {
    g.Step(true,true);
    Check(!g.Charge(.1f,paid) && !paid,"reloading during emergency");
  }
  Check(!g.flying && g.emergency,"resumed boosting too soon");
  g.Step(true,true);
  Check(!g.flying && !g.emergency && g.energy==1,"emergency lockout never cleared");
  g.Step(true,true);
  Check(g.Charge(.01f,paid) && g.flying && g.energy<.99f,"reload and sustained flight must compete");
  const float saved=g.energy;
  g.Step(false,true);
  Check(g.energy>saved && !g.flying,"idle recovery");
  Generator charge;
  charge.energy=.5f;
  for(int i=0;i<180;++i) {
    charge.Step(false,true);
    Check(charge.Charge(.2f/180.f,paid),"normal recharge");
  }
  Check(std::abs(charge.energy-.48f)<.00003f,"passive charge during a 20% three-second reload");
  charge.energy=.25f;
  for(int i=0;i<60;++i) charge.Step(false,true);
  Check(std::abs(charge.energy-.31f)<.00002f,"normal recharge should return 6% per second");
  for(int i=0;i<60;++i) charge.Step(true,true);
  Check(std::abs(charge.energy-.22f)<.00002f,"powered net drain should be 9% per second");
  charge.energy=1.f;
  for(int i=0;i<30;++i) {
    charge.Step(true,true);
    Check(charge.Charge(.25f/30.f,paid),"Rapier discharge");
  }
  Check(std::abs(charge.energy-.705f)<.00003f,"Rapier reload during flight");
  charge={};
  for(int i=0;i<7;++i) {
    Check(!charge.Charge(7.2f,paid) && charge.emergency,"Gungnir charge too early");
    float second=0;
    Check(!charge.Charge(.12f,second) && second==0,"secondary weapon skipped priority");
    for(int t=0;t<500;++t) charge.Step(true,true);
    Check(!charge.emergency && charge.energy==1 && paid==float(i+1),"multi-cycle payment");
  }
  Check(charge.Charge(7.2f,paid) && !paid && std::abs(charge.energy-.8f)<.00001f,"Gungnir final charge");
  Check(charge.Charge(.12f,paid) && std::abs(charge.energy-.68f)<.00001f,"next weapon may now charge");
  Motion v{};
  float height=0;
  for(int i=0;i<120;++i) {
    const auto next=Integrate({v,1,1,.006f,height,true,!i});
    v=next.velocity;
    height+=v.y;
    Check(std::hypot(v.x,v.z)<.351f,"powered horizontal speed cap");
  }
  Check(height>18 && height<28 && std::abs(v.x-v.z)<1e-5f,"powered acceleration");
  auto coast=Integrate({v,0,0,.006f,height,false}).velocity;
  Check(coast.x<v.x && coast.x>v.x*.98f && coast.y<v.y,"momentum on release");
  auto brake=Integrate({v,-1,-1,.006f,height,true}).velocity;
  Check(brake.x<coast.x && brake.x>0,"reverse changes acceleration, not position");
  Motion fall{0,-.37f,0};
  for(int i=0;i<36;++i) fall=Integrate({fall,0,0,.006f,20,true}).velocity;
  Check(fall.y>0,"arrest dive under thrust");
  float y=179;
  Motion climb{};
  for(int i=0;i<600;++i) {
    climb=Integrate({climb,0,0,.006f,y,true}).velocity;
    y+=climb.y;
    Check(y<=187 && std::isfinite(y),"soft flight ceiling");
  }
  Check(std::abs(std::lerp(BeforeWalkBlend(.32f,.08f,.1f),.08f,.1f)-.32f)<1.e-5f,"walk compensation");
  std::cout<<"Wing Diver flight, emergency recharge, air control and shared weapon costs passed\n";
}
