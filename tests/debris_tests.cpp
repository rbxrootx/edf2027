#include "physics/debris_meshes.h"
#include "physics/standing_buildings.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace edf::physics;
using namespace edf::native;
using Matrix=std::array<float,16>;
using Entry=NativeRenderEntry;

namespace {
const NativeRenderClass kWall{.vtable=kBrokenPiece,.name="clBrokenPiece"};
const NativeRenderClass kPost{.vtable=kBrokenObject,.name="clBrokenObject"};
const NativeRenderClass kPlayer{.vtable=kLocalPlayer,.name="clPlayerObject"};
const NativeRenderClass kEnemy{.vtable=0x82005198,.name="clGiantAnt"};

void Check(bool pass,const char* message) {
  if(!pass) throw std::runtime_error(message);
}
bool Near(float a,float b,float eps=.001f) { return std::abs(a-b)<=eps; }
Matrix At(float x,float y,float z) {
  return {1,0,0,0, 0,1,0,0, 0,0,1,0, x,y,z,1};
}
std::shared_ptr<Entry> Model(const NativeRenderClass& kind,uint32_t object,uint64_t lifetime,
                             std::vector<Matrix> pose) {
  auto e=std::make_shared<Entry>();
  e->type=&kind; e->object=object; e->generation=lifetime;
  e->centre={pose.front()[12],0,pose.front()[14],1};
  e->axes={50,0,0,0,0,50,0,0,0,0,50,0}; e->radius=86.6f;
  e->pose=std::make_shared<std::vector<Matrix>>(std::move(pose));
  return e;
}
Registry Frame(uint64_t tick,std::vector<std::shared_ptr<Entry>> entries,bool player=true) {
  auto s=std::make_shared<NativeRenderRegistrySnapshot>();
  s->tick=tick; s->generation=tick;
  if(player) entries.push_back(Model(kPlayer,1,1,{At(0,0,0)}));
  for(auto& e:entries) {
    s->entries.Assign(e,[](const auto& x){ return x->object; });
    s->objects.Set(e->object,e);
  }
  return s;
}
size_t Cubes(const Entry& e,std::span<DebrisMesh> out) {
  for(size_t i=0;i<e.pose->size();++i) out[i]={uint32_t(i),{0,0,0},{.5f,.5f,.5f}};
  return e.pose->size();
}

void History() {
  BlastHistory events;
  std::array<Blast,64> result{};
  uint64_t physics=0,lights=0;
  events.Publish({0,0,0,-4,3});
  events.Publish({0,0,std::numeric_limits<float>::quiet_NaN(),1,4});
  events.Publish({0,0,0,std::numeric_limits<float>::infinity(),5});
  Check(!events.Read(physics,result),"invalid explosions reached the solver");
  for(unsigned i=1;i<=65;++i) events.Publish({1,2,3,float(i),i});
  Check(events.Read(physics,result)==64 && result.front().tick==2 && result.back().tick==65,
        "ring overflow must drop oldest");
  Check(events.Read(lights,std::span(result).first(3))==3 && result[0].tick==63 &&
        result[2].tick==65,"small reader must receive newest events");
  Check(!events.Read(physics,result) && !events.Read(lights,result),"duplicate events replayed");
  events.Publish({1,2,3,1000,66});
  Check(events.Read(lights,result)==1 && result[0].radius==128.f,"unbounded explosion scale");
  Check(events.Read(physics,result)==1 && result[0].tick==66,"readers interfered");
}

void Record() {
  struct Mesh { uint32_t address=16,bone=2; bool skinned=false,uploads_bone=true; std::vector<int> batches{1}; };
  struct Layout { std::array<Mesh,1> meshes{}; bool single_world=false; } layout;
  struct Reader {
    std::array<uint8_t,80> bytes{};
    const uint8_t* Bytes(size_t at,size_t count) const {
      if(at>bytes.size() || count>bytes.size()-at) throw std::runtime_error("bad bounds");
      return bytes.data()+at;
    }
    void Write(size_t at,uint32_t v) {
      for(int i=0;i<4;++i) bytes.at(at+i)=uint8_t(v>>(24-8*i));
    }
  } reader;
  std::array<DebrisMesh,2> out{};
  for(size_t i=0;i<6;++i) reader.Write(32+i*4,std::bit_cast<uint32_t>(float(i)+.5f));
  reader.Write(60,2);
  Check(ReadRigidDebris(layout,reader,out)==1 && out[0].bone==2 &&
        Near(out[0].half[1],1.5f) && Near(out[0].centre[2],5.5f),"bad mesh record conversion");
  reader.Write(60,1);
  Check(!ReadRigidDebris(layout,reader,out),"changed layout bone accepted");
  reader.Write(60,2);
  layout.meshes.front().skinned=true;
  Check(!ReadRigidDebris(layout,reader,out),"skinned bones must not be moved as rubble");
}

void FallingAndExpiry() {
  auto wall=Model(kWall,2,10,{At(-2,12,0),At(2,7,0)});
  auto ant=Model(kEnemy,3,11,{At(1,2,3)});
  auto frame=Frame(1,{wall,ant});
  DebrisWorld simulation;
  auto shown=simulation.Apply(frame,Cubes,{});
  Check(simulation.stats().active==2 && simulation.stats().building_parts==2,"two free building sections expected");
  Check(shown!=frame && shown->objects.at(2)!=wall && shown->objects.at(3)==ant,"changed a non-debris entry");
  Check(shown->entries[1]==shown->objects.at(2),"snapshot map and dense view diverged");
  Check(simulation.Apply(frame,Cubes,{})==shown,"second view advanced simulation");
  const auto first=shown;
  unsigned hits=0,ground=0;
  uint64_t cursor=0;
  std::array<Impact,32> impacts{};
  ImpactsSince(cursor,{});
  for(unsigned tick=2;tick<=360;++tick) {
    const auto previous=shown->objects.at(2)->pose;
    shown=simulation.Apply(Frame(tick,{wall,ant}),Cubes,{});
    auto& e=*shown->objects.at(2);
    Check(e.motion.previous==previous && e.bound_motion.valid && e.bound_motion.tick==tick,
          "missing motion history for previous simulated tick");
    Check(e.centre[1]-e.axes[5]>-.16f,"wall passed through street");
    hits+=simulation.stats().contacts;
    const auto count=ImpactsSince(cursor,impacts);
    Check(count<=4 && count<=simulation.stats().ground_hits,"too many ground contacts in one update");
    for(size_t i=0;i<count;++i) {
      const auto& contact=impacts[i];
      Check(contact.strength>0.f && contact.strength<=1.f && contact.tick==tick && Near(contact.y,0.f),
            "invalid contact intensity, timing or location");
    }
    ground+=unsigned(count);
    if(tick==35) {
      Check(e.pose->at(0)[13]<10.f && e.pose->at(1)[13]<5.f,"gravity did not affect both parts");
      Check(!Near(e.pose->at(0)[0],e.pose->at(1)[0],.0001f),"wall sections not rotating independently");
    }
  }
  Check(hits>0 && ground>0,"no street impacts reported");
  Check(shown->objects.at(2)->centre[1]<1.f,"rubble did not settle");
  Check(wall->pose->at(0)[13]==12.f && frame->objects.at(2)==wall && first->objects.at(2)->pose->at(0)[13]==12.f,
        "guest or earlier snapshot was mutated");
  auto fresh=Model(kPost,2,12,{At(12,8,1)});
  shown=simulation.Apply(Frame(361,{fresh}),Cubes,{});
  Check(simulation.stats().retired==2 && simulation.stats().created==1 &&
        !shown->objects.at(2)->motion.previous && shown->objects.at(2)->centre[1]>7,
        "reused address inherited an unrelated lifetime");
  simulation.Apply(Frame(362,{}),Cubes,{});
  Check(!simulation.stats().active && simulation.stats().retired==1,"dead object retained");
}

void Impulse() {
  auto post=Model(kPost,2,1,{At(3,6,0)});
  DebrisWorld normal,blast;
  Registry a,b;
  const std::array<Blast,1> hit{{{0,6,0,8,2}}};
  for(uint64_t tick=1;tick<=11;++tick) {
    const auto frame=Frame(tick,{post});
    a=normal.Apply(frame,Cubes,{});
    b=blast.Apply(frame,Cubes,tick==2?std::span<const Blast>(hit):std::span<const Blast>{});
    Check(blast.stats().blasts==(tick==2?1:0),"impulse replay or dropped blast");
  }
  Check(b->objects.at(2)->centre[0]>a->objects.at(2)->centre[0]+.4f,"explosion did not push away from epicentre");
  const std::array<Blast,2> early{{{3,6,0,6,13},{4,5,1,7,14}}};
  blast.Apply(Frame(12,{post}),Cubes,early);
  Check(!blast.stats().blasts && !blast.stats().dropped,"future events were consumed early");
  blast.Apply(Frame(13,{post}),Cubes,{});
  Check(blast.stats().blasts==1,"first deferred blast lost");
  blast.Apply(Frame(14,{post}),Cubes,{});
  Check(blast.stats().blasts==1,"second deferred blast lost");
  std::array<Blast,128> storm{};
  for(auto& e:storm) e={-10,6,0,1,12};
  blast.Apply(Frame(15,{post}),Cubes,storm);
  Check(blast.stats().blasts==kMaxBurstImpulses && blast.stats().dropped==storm.size()-kMaxBurstImpulses,
        "unbounded impulse queries");
  blast.Apply(Frame(28,{post}),Cubes,hit);
  Check(blast.stats().steps==4 && !blast.stats().blasts,"unbounded catch-up or stale explosion");
  blast.Apply(Frame(1,{post}),Cubes,{});
  Check(!blast.stats().steps && blast.stats().created==1,"rewound scene kept old body");
}

void BoundsAndFilters() {
  auto prop=Model(kPost,2,1,{{0,0,-1,0, 0,1,0,0, 1,0,0,0, 10,3,8,1}});
  auto hidden=Model(kWall,3,1,{At(3,3,3)}); hidden->hidden=true;
  auto far=Model(kPost,4,1,{At(400,0,0)});
  auto invalid=Model(kPost,5,1,{At(3,3,2)});
  auto flat=Model(kPost,6,1,{Matrix{}});
  auto frame=Frame(1,{prop,hidden,far,invalid,flat});
  DebrisWorld simulation;
  auto shown=simulation.Apply(frame,[](const Entry& e,std::span<DebrisMesh> out) {
    out[0]={0,{1,0,0},{2,1,.5f}};
    out[1]={0,{-1,0,0},{2,1,.5f}};
    if(e.object==5) out[1].half[1]=std::numeric_limits<float>::quiet_NaN();
    return 2;
  },{});
  const auto& e=*shown->objects.at(2);
  Check(simulation.stats().active==1 && simulation.stats().invalid==2 &&
        Near(e.axes[0],.5f) && Near(e.axes[5],1.f) && Near(e.axes[10],3.f),
        "merged rotated hull incorrect");
  Check(shown->objects.at(3)==hidden && shown->objects.at(4)==far &&
        shown->objects.at(5)==invalid && shown->objects.at(6)==flat,"filter or invalid input changed fallback");
  simulation.Reset();
  auto no_player=Frame(1,{prop},false);
  Check(simulation.Apply(no_player,Cubes,{})==no_player,"debris spawned without an active player");
}

void Neighbours() {
  struct Reader {
    std::array<uint8_t,66> bytes{0x82,0x00,0x26,0xbc};
    const uint8_t* Bytes(uint32_t,size_t) const { return bytes.data(); }
  } reader;
  NativeSceneSources city;
  NativeSceneVisibility facade;
  facade.box={8,8,0,1, 2,0,0,0, 0,8,0,0, 0,0,9,0};
  city.Born(11);
  city.PublishVisibility(11,facade);
  city.Born(12);
  facade.box[0]=200;
  city.PublishVisibility(12,facade);
  BuildingIndex index;
  auto buildings=[&](const std::array<float,3>& p,std::span<StandingBox> out){
    return index.Near(city.AcquireSnapshot(),reader,p,out);
  };
  std::array<StandingBox,4> boxes;
  Check(buildings({},boxes)==1 && boxes[0].object==11,"selected wrong building");
  reader.bytes[64]=1;
  Check(!buildings({},boxes),"hidden building retained its collider");
  reader.bytes[64]=0;
  auto post=Model(kPost,2,2,{At(3,10,0)});
  std::array<Blast,1> force{{{0,10,0,16,2}}};
  DebrisWorld world;
  bool hit=false;
  for(unsigned i=1;i<=30;++i) {
    auto frame=world.Apply(Frame(i,{post}),Cubes,i==2?std::span<const Blast>(force):std::span<const Blast>{},buildings);
    Check(world.stats().standing==1 && frame->objects.at(2)->centre[0]<6.4f,"shard tunneled through a standing wall");
    hit=hit || world.stats().contacts;
  }
  Check(hit,"no standing building contact");
  city.Retire(11);
  world.Apply(Frame(31,{post}),Cubes,{},buildings);
  Check(!world.stats().standing,"stale standing collider survived removal");
}

void PublicationSafety() {
  DebrisWorld world;
  auto idle=Frame(3,{Model(kEnemy,7,8,{At(0,0,0)})});
  std::weak_ptr<const NativeRenderRegistrySnapshot> held=idle;
  Check(world.Apply(idle,Cubes,{})==idle && world.Apply(idle,Cubes,{})==idle,
        "idle scene was copied");
  idle.reset();
  Check(held.expired(),"idle simulation retained the render registry");

  auto post=Model(kPost,2,1,{At(3,6,0)});
  auto broken=Frame(4,{post});
  const auto first=world.Apply(broken,Cubes,{});
  const std::array<Blast,1> hit{{{0,6,0,8,4}}};
  Check(world.Apply(broken,Cubes,hit)==first && !world.stats().blasts,
        "second view changed the published simulation");
  world.Apply(Frame(5,{post}),Cubes,{});
  Check(world.stats().blasts==1,"second view dropped a new blast");
  world.Apply(Frame(6,{post}),Cubes,{});
  Check(!world.stats().blasts,"second view replayed an impulse");

  world.Reset();
  std::vector<std::shared_ptr<Entry>> bad;
  for(uint32_t i=0;i<64;++i) bad.push_back(Model(kWall,i+10,1,{At(1,1,1)}));
  bad.push_back(post);
  unsigned attempts=0;
  const auto unreadable=[&](const Entry& e,std::span<DebrisMesh> out)->size_t {
    if(e.object==2) return Cubes(e,out);
    ++attempts;
    if(e.object%2) throw std::runtime_error("unavailable");
    return 0;
  };
  for(unsigned i=1;i<=10;++i) world.Apply(Frame(i,bad),unreadable,{});
  Check(world.stats().active==1 && attempts==64*3,"unsupported entries starved valid models");
  world.Reset();
  attempts=0;
  auto slow=[&](const Entry& e,std::span<DebrisMesh> out)->size_t {
    return ++attempts==1 ? 0 : Cubes(e,out);
  };
  world.Apply(Frame(15,{post}),slow,hit);
  world.Apply(Frame(16,{post}),slow,{});
  Check(world.stats().active==1 && !world.stats().blasts,
        "late mesh publication lost its body or replayed an expired blast");
}

void Rotations() {
  auto mirrored=Model(kWall,2,1,{{-2,0,0,0, 0,3,0,0, 0,0,1,0, 10,7,8,1}});
  auto shear=Model(kPost,3,1,{{1,0,0,0, .2f,1,0,0, 0,0,1,0, 0,3,0,1}});
  DebrisWorld world;
  auto mesh=[](const Entry&,std::span<DebrisMesh> out) {
    out.front()={0,{1,0,0},{.5f,.5f,.5f}};
    return 1;
  };
  for(unsigned tick=1;tick<=15;++tick) {
    auto shown=world.Apply(Frame(tick,{mirrored,shear}),mesh,{});
    const auto& e=*shown->objects.at(2);
    const auto& m=e.pose->front();
    if(tick==1) Check(Near(e.centre[0],8) && Near(e.axes[0],1) && Near(e.axes[5],1.5f),
                      "reflected mesh offset or extent incorrect");
    float det=m[0]*(m[5]*m[10]-m[6]*m[9])-m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
    Check(Near(det,-6.f) && Near(e.centre[0],m[12]+m[0]) && Near(e.centre[1],m[13]+m[1]) &&
          Near(e.centre[2],m[14]+m[2]),"reflected object drifted from physics pivot");
    Check(shown->objects.at(3)==shear && world.stats().active==1,"sheared matrix reached solver");
  }
}

void ContactResponse() {
  // Free-flight trajectories would cross after ten ticks. Use the previous
  // published poses to drive the two blocks into each other above the road.
  auto left=Model(kWall,2,1,{At(-1.5f,12,0)});
  auto right=Model(kWall,3,1,{At(1.5f,12,0)});
  left->motion.previous=std::make_shared<std::vector<Matrix>>(1,At(-1.65f,12,0));
  right->motion.previous=std::make_shared<std::vector<Matrix>>(1,At(1.65f,12,0));
  DebrisWorld world;
  unsigned hits=0;
  for(unsigned tick=1;tick<=18;++tick) {
    const auto view=world.Apply(Frame(tick,{left,right}),Cubes,{});
    const auto& a=view->objects.at(2)->centre;
    const auto& b=view->objects.at(3)->centre;
    Check(b[0]-a[0]>.65f && a[1]>10.f && b[1]>10.f,"airborne sections passed through one another");
    Check(!world.stats().ground_hits,"airborne collision mistaken for a street impact");
    hits+=world.stats().contacts;
  }
  Check(hits>0,"airborne collision absent");
  world.Reset();

  // A gently placed block should settle silently. A remote blast should not
  // wake it. A close one must reach the sleeping island and cause motion.
  auto block=Model(kWall,2,2,{At(1,4.43f,0)});
  block->centre[1]=4.f;
  uint64_t cursor=0;
  std::array<Impact,4> impacts;
  ImpactsSince(cursor,{});
  Registry view;
  for(unsigned tick=1;tick<=240;++tick) {
    view=world.Apply(Frame(tick,{block}),Cubes,{});
    Check(!ImpactsSince(cursor,impacts),"resting object generated hard ground impacts");
  }
  Check(!world.stats().awake && Near(world.stats().floor,4.f),"body failed to settle on a raised street");
  const auto start=view->objects.at(2)->centre;
  const std::array<Blast,1> far{{{70,4,0,4,241}}},close{{{0,4,0,8,242}}};
  world.Apply(Frame(241,{block}),Cubes,far);
  Check(!world.stats().awake,"far blast woke a distant body");
  view=world.Apply(Frame(242,{block}),Cubes,close);
  Check(world.stats().awake==1 && view->objects.at(2)->centre[0]>start[0]+.02f,
        "close blast could not move a sleeping body");
}

void CityBlocks() {
  std::vector<std::shared_ptr<Entry>> objects;
  for(unsigned building=0;building<4;++building) {
    const float x=float(building%2)*23.f-11.5f,z=float(building/2)*23.f-11.5f;
    objects.push_back(Model(kWall,building+2,1,std::vector<Matrix>(32,At(x,0,z))));
  }
  const auto slabs=[](const Entry& e,std::span<DebrisMesh> out) {
    // Four storeys of eight beams sharing the foundation transform.
    for(unsigned i=0;i<32;++i) {
      const float x=float(i%4)*4.f-6.f,z=float((i/4)%2)*8.f-4.f;
      out[i]={i,{x,float(i/8)*3.f+1.5f,z},{2.f,1.5f,4.f}};
    }
    return e.pose->size();
  };
  DebrisWorld world;
  const std::array<Blast,2> blast{{{-11.5f,1.f,-11.5f,16,24},{11.5f,1.f,11.5f,16,24}}};
  unsigned contacts=0;
  for(unsigned tick=1;tick<=180;++tick) {
    auto view=world.Apply(Frame(tick,objects),slabs,tick==24?std::span<const Blast>(blast):std::span<const Blast>{});
    const auto& stats=world.stats();
    Check(stats.building_parts==(tick==1?64:128),"partial building admitted under batch budget");
    Check(stats.blasts==(tick==24?2:0),"clustered blast missed a building");
    contacts+=stats.ground_hits;
    for(auto& e:objects) {
      const auto& shown=view->objects.at(e->object);
      for(auto& matrix:*shown->pose) for(auto v:matrix) Check(std::isfinite(v),"non-finite building pose");
      Check(std::isfinite(shown->radius) && shown->radius<200.f,"invalid moving building bounds");
    }
  }
  Check(contacts>0,"clustered collapse did not reach street");
  world.Apply(Frame(181,{}),slabs,{});
  Check(world.stats().retired==128 && !world.stats().active,"building lifetime leaked bodies");
}

void Stress() {
  std::vector<std::shared_ptr<Entry>> objects;
  for(uint32_t i=0;i<620;++i) {
    float x=float(int(i%25)-12)*1.5f;
    float z=float(int(i/25)-12)*1.5f;
    objects.push_back(Model(i<60?kWall:kPost,i+2,1,{At(x,float(i%8)+1,z)}));
  }
  DebrisWorld world;
  std::vector<double> costs;
  for(unsigned tick=1;tick<=360;++tick) {
    const auto input=Frame(tick,objects);
    const auto view=world.Apply(input,Cubes,{});
    const auto& stats=world.stats();
    Check(stats.active<=kMaxDebrisBodies && stats.created<=80,"body budget");
    Check(input->entries.size()==view->entries.size(),"budget overflow discarded a visible prop");
    if(tick==12) Check(stats.active==kMaxDebrisBodies && stats.building_parts==60,"building sections were not prioritized");
    costs.push_back(stats.elapsed_ms);
  }
  std::sort(costs.begin(),costs.end());
  std::cout<<"Synthetic collapse with 620 models over 360 updates (ms): median "<<costs[180]
           <<", p95 "<<costs[342]<<", p99 "<<costs[356]<<", peak "<<costs.back()<<"\n";
}
}
int main() {
  try {
    History(); Record(); FallingAndExpiry(); Impulse(); BoundsAndFilters(); Neighbours();
    PublicationSafety(); Rotations(); ContactResponse(); CityBlocks(); Stress();
    std::cout<<"Box3D building sections, ground impacts, blast impulses, motion, lifetimes and limits passed\n";
  } catch(const std::exception& e) {
    std::cerr<<"Box3D test failed: "<<e.what()<<"\n";
    return 1;
  }
}
