#pragma once
#include "debris.h"
#include "../native_graphics/native_scene_sources.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <span>
#include <unordered_map>

namespace edf::physics {
// Keep the immutable visibility boxes for plausible building-sized objects.
// A collapse changes only a few chunks in the scene publication, so after
// first use this need not scan the whole city to remove a demolished block.
class BuildingIndex {
 public:
  using Sources=std::shared_ptr<const native::NativeSceneSources>;
  void Clear() { sources_.reset(); candidates_.clear(); }
  template<class Reader>
  size_t Near(const Sources& sources,const Reader& reader,const std::array<float,3>& origin,
              std::span<StandingBox> output) {
    if(!sources || output.empty()) { Clear(); return 0; }
    Update(sources);
    size_t size=0;
    auto distance=[&](const StandingBox& block) {
      const float x=block.bounds[0]-origin[0],z=block.bounds[2]-origin[2];
      return x*x+z*z;
    };
    auto nearer=[&](const StandingBox& a,const StandingBox& b) {
      const float da=distance(a),db=distance(b);
      return da!=db?da<db:a.object<b.object;
    };
    for(const auto& [key,block]:candidates_) {
      if(distance(block)>175.f*175.f || (size==output.size() && !nearer(block,output.front()))) continue;
      // These two route words can change between publications. Check only
      // nearby candidates, exactly as native static visibility does.
      try {
        if(!key || key>UINT32_MAX-66u) continue;
        const auto* p=reader.Bytes(key,66);
        const auto vtable=(uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];
        if(vtable!=0x820026bcu || p[64] || p[65]) continue; // clBuilding
      } catch(const std::runtime_error&) { continue; }
      if(size==output.size()) { std::pop_heap(output.begin(),output.end(),nearer); --size; }
      output[size++]=block;
      std::push_heap(output.begin(),output.begin()+size,nearer);
    }
    std::sort_heap(output.begin(),output.begin()+size,nearer);
    return size;
  }
 private:
  static bool Suitable(const std::array<float,16>& box) {
    for(auto f:box) if(!(std::abs(f)<100000.f)) return false;
    for(size_t i=4;i<16;i+=4) {
      const float n=box[i]*box[i]+box[i+1]*box[i+1]+box[i+2]*box[i+2];
      if(n<1.5f*1.5f || n>150.f*150.f) return false;
    }
    return true;
  }
  void Update(const Sources& sources) {
    if(sources_.get()==sources.get()) return;
    if(!sources_ || !sources->SameCandidates(*sources_)) {
      static const native::NativeSceneSources empty;
      sources->OwnerDifferences(sources_?*sources_:empty,[&](uint32_t owner) {
        const auto* v=sources->FindCandidateView(owner).visibility;
        if(!v || !Suitable(v->box)) { candidates_.erase(owner); return; }
        candidates_[owner]={owner,sources->Generation(owner),v->box};
      });
    }
    sources_=sources;
  }
  Sources sources_;
  std::unordered_map<uint32_t,StandingBox> candidates_;
};
} // namespace edf::physics
