#include "debris.h"
#include <box3d/box3d.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace edf::physics {
namespace {
using Row = std::array<float,16>;
using Entry = native::NativeRenderEntry;
using EntryRef = std::shared_ptr<const Entry>;
using Clock = std::chrono::steady_clock;
constexpr float kRadius=175.f;
constexpr unsigned kStepLimit=4;
constexpr size_t kMaxCandidates=768;
constexpr size_t kMaxReads=64;
constexpr unsigned kMaxReadAttempts=3;
constexpr unsigned kMaxNewBodies=80;
constexpr unsigned kPropReserve=24;

template<size_t N> b3Vec3 Vector(const std::array<float,N>& values,size_t start=0) {
  return {values[start],values[start+1],values[start+2]};
}
template<size_t N> void Store(std::array<float,N>& values,size_t start,b3Vec3 v) {
  values[start]=v.x; values[start+1]=v.y; values[start+2]=v.z;
}
bool Finite(b3Vec3 v,float limit=100000.f) {
  return std::abs(v.x)<limit && std::abs(v.y)<limit && std::abs(v.z)<limit;
}
b3Vec3 Abs(b3Vec3 v) { return {std::abs(v.x),std::abs(v.y),std::abs(v.z)}; }
b3Vec3 Min(b3Vec3 a,b3Vec3 b) { return {std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)}; }
b3Vec3 Max(b3Vec3 a,b3Vec3 b) { return {std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)}; }
b3Vec3 Transform(const Row& m,b3Vec3 v) {
  auto position=Vector(m,12);
  position=b3Add(position,b3MulSV(v.x,Vector(m,0)));
  position=b3Add(position,b3MulSV(v.y,Vector(m,4)));
  return b3Add(position,b3MulSV(v.z,Vector(m,8)));
}

struct Bounds {
  b3Vec3 lo{1e10f,1e10f,1e10f},hi{-1e10f,-1e10f,-1e10f};
  void Include(b3Vec3 p,b3Vec3 extent) {
    lo=Min(lo,b3Sub(p,extent));
    hi=Max(hi,b3Add(p,extent));
  }
  bool Valid() const { return lo.x<=hi.x && lo.y<=hi.y && lo.z<=hi.z; }
  b3Vec3 Half() const { return b3MulSV(.5f,b3Sub(hi,lo)); }
  b3Vec3 Centre() const { return b3MulSV(.5f,b3Add(hi,lo)); }
};
struct Piece {
  b3BodyId id{};
  uint32_t bone=0;
  Row original{};
  b3Vec3 pivot{},extent{};
  b3Quat orientation{};
};
struct Actor {
  uint64_t lifetime=0;
  size_t pose_count=0;
  std::vector<Piece> pieces;
  EntryRef displayed;
  uint64_t tick=0;
  bool building=false,complete=false;
};
struct Candidate {
  const Entry* entry;
  float distance_squared;
  bool building;
};
bool Prefer(const Candidate& a,const Candidate& b) {
  if(a.building!=b.building) return a.building;
  if(a.distance_squared!=b.distance_squared) return a.distance_squared<b.distance_squared;
  return a.entry->object<b.entry->object;
}
// A stable spin per part, entirely local to the visual simulation. Do not
// consume a value from EDF's random number generators or perturb a replay.
float Noise(uint32_t& seed) {
  seed=seed*1664525u+1013904223u;
  return float(seed>>8)*(2.f/16777216.f)-1.f;
}
bool Prepare(Piece& piece,const Row& m,const Bounds& bounds) {
  if(!bounds.Valid()) return false;
  b3Vec3 x=Vector(m),y=Vector(m,4),z=Vector(m,8);
  const b3Vec3 scale{b3Length(x),b3Length(y),b3Length(z)};
  if(!Finite(scale,12.f) || std::min({scale.x,scale.y,scale.z})<.02f) return false;
  x=b3Normalize(x); y=b3Normalize(y); z=b3Normalize(z);
  if(std::abs(b3Dot(x,y))>.08f || std::abs(b3Dot(x,z))>.08f || std::abs(b3Dot(y,z))>.08f) return false;
  const auto orthogonal=b3Normalize(b3Cross(x,y));
  // A negative scale on a mesh is harmless. Preserve it in the draw matrix
  // but supply a right-handed rotation to the physics solver.
  const b3Matrix3 basis{x,b3Cross(orthogonal,x),orthogonal};
  piece.orientation=b3NormalizeQuat(b3MakeQuatFromMatrix(&basis));
  piece.pivot=Transform(m,bounds.Centre());
  piece.extent=b3Mul(bounds.Half(),scale);
  if(!Finite(piece.pivot) || !Finite(piece.extent,60.f) || b3LengthSquared(piece.extent)<.0025f) return false;
  piece.original=m;
  return true;
}

b3Vec3 WorldExtent(b3Quat q,b3Vec3 half) {
  const auto x=Abs(b3RotateVector(q,{half.x,0,0}));
  const auto y=Abs(b3RotateVector(q,{0,half.y,0}));
  const auto z=Abs(b3RotateVector(q,{0,0,half.z}));
  return b3Add(x,b3Add(y,z));
}

void ApplyTransform(const Piece& piece,b3WorldTransform t,Row& m,Bounds& aggregate) {
  const auto position=b3ToVec3(t.p);
  const auto delta=b3MulQuat(t.q,b3Conjugate(piece.orientation));
  m=piece.original;
  for(size_t i=0;i<12;i+=4) Store(m,i,b3RotateVector(delta,Vector(m,i)));
  const auto off=b3Sub(Vector(m,12),piece.pivot);
  Store(m,12,b3Add(position,b3RotateVector(delta,off)));
  aggregate.Include(position,WorldExtent(t.q,piece.extent));
}

bool Match(const EntryRef* e,uint64_t lifetime) {
  return e && *e && (*e)->generation==lifetime;
}

} // namespace

struct DebrisWorld::State {
  b3WorldId world{};
  b3ShapeId ground_shape{};
  std::array<Impact,4> impacts{};
  uint64_t tick=0;
  float floor=0;
  unsigned bodies=0;
  std::unordered_map<uint32_t,Actor> actors;
  // A layout can trail its first pose by a publication. Retry only briefly
  // so a crowd of unsupported objects cannot starve the next valid meshes.
  struct Visit { uint64_t lifetime; unsigned attempts=kMaxReadAttempts; };
  std::unordered_map<uint32_t,Visit> seen;
  std::vector<Candidate> candidates;
  struct Obstacle { StandingBox box; b3BodyId body; };
  std::vector<Obstacle> standing;
  uint64_t last_scenery=0;
  std::array<float,3> focus{};
  std::array<Blast,kMaxBurstImpulses> queued{};
  size_t queued_count=0;
  Registry cached;
  std::weak_ptr<const native::NativeRenderRegistrySnapshot> prior;
  DebrisFrameStats stats{};
  ~State() { Close(); }
  void Close() {
    if(B3_IS_NON_NULL(world)) b3DestroyWorld(world);
    world={};
    bodies=0;
    actors.clear();
    standing.clear(); last_scenery=0;
  }
  void Reset() {
    Close();
    seen.clear(); candidates.clear();
    queued_count=0;
    cached.reset(); prior.reset();
    tick=0;
    stats={};
  }
  bool Open(b3Vec3 anchor) {
    if(B3_IS_NON_NULL(world)) return true;
    auto config=b3DefaultWorldDef();
    // EDF's Y axis points up and its soldier velocity drops .006 per
    // 60 Hz tick. Keep broken parts on that same gravity scale.
    config.gravity={0,-21.6f,0};
    config.maximumLinearSpeed=65.f;
    config.workerCount=1;
    constexpr int fixed=1+int(kMaxStandingBuildings);
    config.capacity={fixed,int(kMaxDebrisBodies),fixed,int(kMaxDebrisBodies),int(kMaxDebrisBodies*3)};
    config.enableSleep=true;
    config.enableContinuous=true;
    world=b3CreateWorld(&config);
    if(B3_IS_NULL(world)) return false;
    // Map01 is nearly level at road height. A clBrokenPiece reports the
    // building foundation as its origin. Use that height as the local street.
    floor=std::abs(anchor.y)<1.f?0.f:anchor.y;
    auto def=b3DefaultBodyDef();
    def.position=b3ToPos({anchor.x,floor-2.f,anchor.z});
    const auto ground=b3CreateBody(world,&def);
    auto shape=b3DefaultShapeDef();
    shape.baseMaterial.friction=.90f;
    const auto hull=b3MakeBoxHull(768.f,2.f,768.f);
    if(B3_IS_NON_NULL(ground)) ground_shape=b3CreateHullShape(ground,&shape,&hull.base);
    if(B3_IS_NULL(ground) || B3_IS_NULL(ground_shape)) {
      Close();
      return false;
    }
    return true;
  }

  void Retire(const native::NativeRenderRegistrySnapshot& snapshot) {
    std::erase_if(actors,[&](const auto& item) {
      const auto& [object,actor]=item;
      const auto entry=snapshot.objects.Find(object);
      if(Match(entry,actor.lifetime) && (*entry)->pose && (*entry)->pose->size()==actor.pose_count &&
         (*entry)->type && (*entry)->type->vtable==(actor.building?kBrokenPiece:kBrokenObject)) return false;
      for(const auto& piece:actor.pieces) b3DestroyBody(piece.id);
      bodies-=unsigned(actor.pieces.size());
      stats.retired+=unsigned(actor.pieces.size());
      return true;
    });
    std::erase_if(seen,[&](const auto& item){ return !Match(snapshot.objects.Find(item.first),item.second.lifetime); });
    if(actors.empty() && B3_IS_NON_NULL(world)) Close();
  }

  void Gather(const native::NativeRenderRegistrySnapshot& snapshot) {
    candidates.clear();
    std::array<b3Vec3,2> players{};
    size_t count=0;
    for(const auto& e:snapshot.entries) {
      if(!e || !e->type || e->type->vtable!=kLocalPlayer || e->hidden) continue;
      const auto pos=Vector(e->centre);
      if(Finite(pos)) players[count++]=pos;
      if(count==players.size()) break;
    }
    if(!count) return;
    Store(focus,0,players.front());
    for(const auto& e:snapshot.entries) {
      if(!e || !e->type || e->hidden) continue;
      const bool building=e->type->vtable==kBrokenPiece;
      if(!building && e->type->vtable!=kBrokenObject) continue;
      if(!e->pose || e->pose->empty() || e->pose->size()>kMaxDebrisParts) continue;
      const auto status=seen.find(e->object);
      if(status!=seen.end() && status->second.attempts>=kMaxReadAttempts) continue;
      const auto pos=Vector(e->centre);
      if(!Finite(pos)) continue;
      float distance=std::numeric_limits<float>::max();
      for(size_t i=0;i<count;++i) distance=std::min(distance,b3LengthSquared(b3Sub(pos,players[i])));
      if(distance>kRadius*kRadius) continue;
      const Candidate candidate{e.get(),distance,building};
      if(candidates.size()<kMaxCandidates) {
        candidates.push_back(candidate);
        if(candidates.size()==kMaxCandidates) std::make_heap(candidates.begin(),candidates.end(),Prefer);
      } else if(Prefer(candidate,candidates.front())) {
        std::pop_heap(candidates.begin(),candidates.end(),Prefer);
        candidates.back()=candidate;
        std::push_heap(candidates.begin(),candidates.end(),Prefer);
      }
    }
    std::sort(candidates.begin(),candidates.end(),Prefer);
  }

  bool AddPiece(Piece& piece,const Entry& entry,bool building) {
    const auto anchor=Vector(entry.centre);
    const auto delta=b3Sub(piece.pivot,anchor);
    if(b3LengthSquared(delta)>180.f*180.f || !Open(anchor)) return false;
    auto body=b3DefaultBodyDef();
    body.type=b3_dynamicBody;
    body.position=b3ToPos(piece.pivot);
    body.rotation=piece.orientation;
    body.linearDamping=.16f; body.angularDamping=.55f;
    body.sleepThreshold=.22f;
    // Begin with the captured movement when available. A brand new piece
    // has no pose history, so give it a small outward collapse impulse.
    uint32_t seed=entry.object^(piece.bone*0x9e3779b9u);
    const b3Vec3 axis{Noise(seed),Noise(seed),Noise(seed)};
    const auto outward=b3Normalize(b3Vec3{delta.x+axis.x,0,delta.z+axis.z});
    body.linearVelocity=b3MulSV(building?1.5f:2.7f,outward);
    body.linearVelocity.y=building?.35f:2.3f;
    if(entry.motion.previous && piece.bone<entry.motion.previous->size()) {
      const auto initial=Vector((*entry.motion.previous)[piece.bone],12);
      const auto v=b3MulSV(60.f,b3Sub(Vector(piece.original,12),initial));
      const auto speed2=b3LengthSquared(v);
      if(speed2>.2f && speed2<35.f*35.f) body.linearVelocity=v;
    }
    body.angularVelocity=b3MulSV(building?.75f:3.2f,axis);
    auto shape=b3DefaultShapeDef();
    shape.density=building?6.f:2.f;
    shape.baseMaterial.friction=.73f; shape.baseMaterial.restitution=.19f;
    shape.enableHitEvents=true;
    // Shrink the proxy slightly so adjacent facade sections do not start
    // interpenetrating. Give very thin panels sufficient collision thickness.
    const auto h=Max({.085f,.085f,.085f},b3MulSV(building?.86f:.94f,piece.extent));
    const auto hull=b3MakeBoxHull(h.x,h.y,h.z);
    piece.id=b3CreateBody(world,&body);
    if(B3_IS_NULL(piece.id)) return false;
    const auto result=b3CreateHullShape(piece.id,&shape,&hull.base);
    if(B3_IS_NULL(result)) { b3DestroyBody(piece.id); return false; }
    ++bodies;
    ++stats.created;
    return true;
  }

  void Register(const ReadDebrisMeshes& read) {
    if(candidates.empty() || !read) return;
    std::array<DebrisMesh,kMaxDebrisMeshes> meshes{};
    unsigned reads=0;
    // Reserve space for street props during a large collapse. The first
    // several buildings alone can otherwise consume the entire budget.
    const bool street=std::any_of(candidates.begin(),candidates.end(),[](const Candidate& c){return !c.building;});
    unsigned building_count=0;
    for(const auto& [key,a]:actors) if(a.building) building_count+=unsigned(a.pieces.size());
    const unsigned building_limit=kMaxDebrisBodies-(street?kPropReserve:0u);
    for(const auto& candidate:candidates) {
      const auto& entry=*candidate.entry;
      if(bodies>=kMaxDebrisBodies || (candidate.building && building_count>=building_limit)) {
        // Entries passed over at the budget ceiling retain the game's
        // animation for their entire remaining lifetime. No late takeover.
        seen[entry.object]={entry.generation};
        ++stats.limited;
        continue;
      }
      if(reads>=kMaxReads || stats.created>=kMaxNewBodies) { ++stats.limited; continue; }
      ++reads;
      size_t count=0;
      try { count=read(entry,meshes); }
      catch(const std::runtime_error&) { count=0; }
      if(!count || count>meshes.size()) {
        ++stats.invalid;
        auto it=seen.try_emplace(entry.object,Visit{entry.generation,0}).first;
        ++it->second.attempts;
        continue;
      }
      std::array<Bounds,kMaxDebrisParts> bounds{};
      // Multiple material records may share a bone. They must share a body.
      bool valid=true;
      for(size_t i=0;i<count;++i) {
        const auto& mesh=meshes[i];
        auto half=Vector(mesh.half),local=Vector(mesh.centre);
        if(mesh.bone>=entry.pose->size() || !Finite(local,200.f) ||
           !Finite(half,100.f) || std::min({half.x,half.y,half.z})<0) {
          valid=false;
          break;
        }
        bounds[mesh.bone].Include(local,half);
      }
      if(!valid) { ++stats.invalid; seen[entry.object]={entry.generation}; continue; }
      const auto parts=unsigned(std::count_if(bounds.begin(),bounds.end(),[](const Bounds& box){ return box.Valid(); }));
      if(bodies+parts>kMaxDebrisBodies || (candidate.building && building_count+parts>building_limit)) {
        // Don't split a building between two solvers if it cannot fit.
        ++stats.limited;
        seen[entry.object]={entry.generation};
        continue;
      }
      if(stats.created+parts>kMaxNewBodies) { ++stats.limited; continue; }
      seen[entry.object]={entry.generation};
      Actor actor;
      actor.lifetime=entry.generation;
      actor.pose_count=entry.pose->size();
      actor.pieces.reserve(std::min(count,actor.pose_count));
      actor.building=candidate.building;
      actor.complete=true;
      for(uint32_t i=0;i<actor.pose_count;++i) {
        if(!bounds[i].Valid()) continue;
        Piece piece;
        piece.bone=i;
        if(!Prepare(piece,(*entry.pose)[i],bounds[i]) || !AddPiece(piece,entry,candidate.building)) {
          actor.complete=false;
          ++stats.invalid;
          continue;
        }
        if(candidate.building) ++building_count;
        actor.pieces.push_back(piece);
      }
      if(!actor.pieces.empty()) actors.emplace(entry.object,std::move(actor));
    }
  }

  void Scenery(const ReadBuildings& read) {
    if(!bodies || !read) return;
    if(last_scenery && tick-last_scenery<15 && !stats.created && !stats.retired) return;
    last_scenery=tick;
    std::array<StandingBox,kMaxStandingBuildings> boxes;
    const auto n=std::min(read(focus,boxes),boxes.size());
    std::erase_if(standing,[&](const Obstacle& obstacle) {
      if(std::find(boxes.begin(),boxes.begin()+n,obstacle.box)!=boxes.begin()+n) return false;
      b3DestroyBody(obstacle.body);
      return true;
    });
    for(size_t i=0;i<n;++i) {
      const auto& block=boxes[i];
      if(!block.object || std::any_of(standing.begin(),standing.end(),[&](const Obstacle& o){
        return block.object==o.box.object;
      })) continue;
      const auto& box=block.bounds;
      auto x=Vector(box,4),y=Vector(box,8),z=Vector(box,12);
      const b3Vec3 h{b3Length(x),b3Length(y),b3Length(z)};
      if(!Finite(Vector(box)) || !Finite(h,151.f) || std::min({h.x,h.y,h.z})<.5f) continue;
      x=b3Normalize(x); y=b3Normalize(y); z=b3Normalize(z);
      if(std::abs(b3Dot(x,y))>.08f || std::abs(b3Dot(x,z))>.08f || std::abs(b3Dot(y,z))>.08f) continue;
      const auto az=b3Normalize(b3Cross(x,y));
      const b3Matrix3 basis{x,b3Cross(az,x),az};
      auto def=b3DefaultBodyDef();
      def.position=b3ToPos(Vector(box));
      def.rotation=b3NormalizeQuat(b3MakeQuatFromMatrix(&basis));
      const auto wall=b3CreateBody(world,&def);
      if(B3_IS_NULL(wall)) continue;
      auto shape=b3DefaultShapeDef();
      shape.baseMaterial.friction=.65f;
      // The visibility box includes awnings. Keep the collider inside it.
      const auto hull=b3MakeBoxHull(.94f*h.x,.98f*h.y,.94f*h.z);
      if(B3_IS_NULL(b3CreateHullShape(wall,&shape,&hull.base))) b3DestroyBody(wall);
      else standing.push_back({block,wall});
    }
  }

  int32_t Age(const Blast& event) const { return int32_t(uint32_t(tick)-event.tick); }
  void Queue(std::span<const Blast> blasts) {
    // Keep a brief window for an effect published before its mesh.
    const auto fresh=[this](const Blast& event){ return Age(event)>=-8 && Age(event)<=8; };
    size_t kept=0;
    for(size_t i=0;i<queued_count;++i)
      if(fresh(queued[i])) queued[kept++]=queued[i];
    queued_count=kept;
    for(const auto& b:blasts) {
      if(!fresh(b) || !Finite({b.x,b.y,b.z}) ||
         !(b.radius>0.f && b.radius<=128.f)) { ++stats.dropped; continue; }
      if(queued_count<queued.size()) queued[queued_count++]=b;
      else {
        // A huge effects command must not issue a spatial query per effect.
        auto smallest=std::min_element(queued.begin(),queued.end(),[](auto& a,auto& b){return a.radius<b.radius;});
        if(b.radius>smallest->radius) *smallest=b;
        ++stats.dropped;
      }
    }
  }

  void Impulses() {
    if(!bodies) return;
    size_t kept=0;
    for(size_t i=0;i<queued_count;++i) {
      const auto& b=queued[i];
      // Effects can reach the renderer a few ticks before their registry
      // publication. Preserve those until the corresponding geometry arrives.
      if(Age(b)<0) { queued[kept++]=b; continue; }
      auto def=b3DefaultExplosionDef();
      def.position=b3ToPos({b.x,b.y,b.z});
      def.radius=std::clamp(b.radius*.8f,.6f,48.f);
      def.falloff=std::clamp(b.radius*1.2f,2.f,64.f);
      def.impulsePerArea=std::clamp(b.radius*2.8f,2.f,38.f);
      b3World_Explode(world,&def);
      ++stats.blasts;
    }
    queued_count=kept;
  }

  void GroundImpacts(const b3ContactEvents& events) {
    for(int i=0;i<events.hitCount;++i) {
      const auto& hit=events.hitEvents[i];
      if(hit.approachSpeed<=2.f || (!B3_ID_EQUALS(hit.shapeIdA,ground_shape) &&
                                   !B3_ID_EQUALS(hit.shapeIdB,ground_shape))) continue;
      const auto p=b3ToVec3(hit.point);
      if(!Finite(p)) continue;
      ++stats.ground_hits;
      const auto intensity=std::min(1.f,(hit.approachSpeed-2.f)/18.f);
      auto* slot=&impacts.front();
      for(auto& candidate:impacts) {
        const auto dx=p.x-candidate.x,dz=p.z-candidate.z;
        if(candidate.strength>0 && dx*dx+dz*dz<16.f) { slot=&candidate; break; }
        if(candidate.strength<slot->strength) slot=&candidate;
      }
      if(intensity>slot->strength) *slot={p.x,floor,p.z,intensity,uint32_t(tick)};
    }
  }

  Registry Present(const Registry& input) {
    auto out=std::make_shared<native::NativeRenderRegistrySnapshot>(*input);
    auto key=[](const EntryRef& entry){return entry->object;};
    for(auto& [object,actor]:actors) {
      const auto& original=input->objects.at(object);
      auto pose=std::make_shared<std::vector<Row>>(*original->pose);
      Bounds aggregate;
      bool changed=false;
      for(const auto& piece:actor.pieces) {
        if(actor.building) ++stats.building_parts;
        if(b3Body_IsAwake(piece.id)) ++stats.awake;
        const auto t=b3Body_GetTransform(piece.id);
        if(!Finite(b3ToVec3(t.p)) || !Finite(t.q.v,1.01f) || !(std::abs(t.q.s)<=1.01f)) continue;
        ApplyTransform(piece,t,(*pose)[piece.bone],aggregate);
        changed=true;
      }
      if(!changed) continue;
      auto entry=std::make_shared<Entry>(*original);
      if(actor.complete && aggregate.Valid()) {
        Store(entry->centre,0,aggregate.Centre());
        const auto half=aggregate.Half();
        entry->axes={half.x,0,0,0, 0,half.y,0,0, 0,0,half.z,0};
        entry->radius=b3Length(half);
      }
      entry->pose=std::move(pose);
      entry->motion={{},tick,false};
      entry->bound_motion={};
      if(actor.displayed && actor.tick+1==tick) {
        entry->motion.previous=actor.displayed->pose;
        entry->bound_motion={true,tick,actor.displayed->centre,actor.displayed->axes,actor.displayed->radius};
      }
      actor.tick=tick;
      actor.displayed=entry;
      out->entries.Assign(entry,key);
      out->objects.Set(object,std::move(entry));
    }
    return out;
  }

  Registry Run(const Registry& input,const ReadDebrisMeshes& read,std::span<const Blast> blasts,const ReadBuildings& buildings) {
    if(!input || input->entries.empty()) { Reset(); return input; }
    if(input==prior.lock()) {
      // A second view can observe newly published events. Never change an
      // already presented physics state or run a second burst of queries.
      if(!blasts.empty()) Queue(blasts);
      return cached?cached:input;
    }
    const auto start=Clock::now();
    if(input->tick<tick || input->tick-tick>180u) Reset();
    const auto delta=tick?input->tick-tick:0;
    tick=input->tick;
    stats={};
    stats.tick=tick;
    Retire(*input);
    Gather(*input);
    Register(read);
    Scenery(buildings);
    stats.standing=unsigned(standing.size());
    Queue(blasts);
    Impulses();
    if(bodies) {
      impacts={};
      const auto count=std::min<uint64_t>(delta,kStepLimit);
      for(unsigned i=0;i<count;++i) {
        b3World_Step(world,1.f/60.f,2);
        const auto events=b3World_GetContactEvents(world);
        GroundImpacts(events);
        stats.contacts+=unsigned(events.hitCount);
        ++stats.steps;
      }
      for(const auto& e:impacts) if(e.strength>0) GroundContacts().Publish(e);
    }
    stats.active=bodies;
    stats.floor=floor;
    prior=input;
    // In normal play without active debris, keep only a weak reference.
    cached=bodies?Present(input):Registry{};
    stats.elapsed_ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    return cached?cached:input;
  }
};

DebrisWorld::DebrisWorld() : state_(std::make_unique<State>()) {}
DebrisWorld::~DebrisWorld()=default;
Registry DebrisWorld::Apply(const Registry& input,const ReadDebrisMeshes& read,std::span<const Blast> blasts,
                            const ReadBuildings& buildings) {
  return state_->Run(input,read,blasts,buildings);
}
void DebrisWorld::Reset() { state_->Reset(); }
const DebrisFrameStats& DebrisWorld::stats() const noexcept { return state_->stats; }
} // namespace edf::physics
