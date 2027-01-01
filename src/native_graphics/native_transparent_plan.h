#pragma once

#include "native_graphics/native_full_frame_effects.h"

namespace edf::native {

// A non-owning transparent draw schedule. The pass keeps its effect arrays
// and the model snapshots alive for every recording slice. Sorting references
// avoids a shared allocation and a type-erased callback for each smoke puff.
struct NativeTransparentEntry {
  uint16_t key = 0;
  uint32_t order = 0;
  size_t model = 0;
  NativeEffectItem* effect = nullptr;
  uint32_t merged = 0;

  bool operator<(const NativeTransparentEntry& other) const {
    return key != other.key ? key > other.key : order < other.order;
  }
};

inline void AppendNativeTransparentEffects(std::vector<NativeTransparentEntry>& entries,
                                           std::span<NativeEffectItem> items) {
  for(auto& item:items)
    if(NativeTransparentKeyDrawn(item.key)) entries.push_back({item.key,item.order,0,&item});
}

// The guest has already updated lifetimes and generated all vertices.
// Combine only adjacent runs of *independent particle quads* whose complete
// activation is identical. Keep their order, never span a model or strip,
// and stay within the guest's 1,000-record DrawPrimitiveUP limit.
inline size_t PrepareNativeTransparentPlan(std::vector<NativeTransparentEntry>& entries, bool combine) {
  std::stable_sort(entries.begin(), entries.end());
  if(!combine) return 0;
  const auto before = entries.size();
  size_t out = 0;
  for(auto entry : entries) {
    auto* item = entry.effect;
    if(out && item && item->draws.size()==1 && entries[out-1].effect &&
       entries[out-1].effect->draws.size()==1) {
      auto& dst = entries[out-1].effect->draws.front();
      const auto& src = item->draws.front();
      if(dst.kind==NativeEffectDraw::Kind::Particles && !dst.empty() && !src.empty() &&
         dst.vertex_count()%4==0 && src.vertex_count()%4==0 &&
         uint64_t(dst.vertex_count()) + src.vertex_count() <= 4*kNativeParticleRecordsPerCall &&
         dst.encoded_calls.empty() && src.encoded_calls.empty() &&
         NativeEffectDrawsShareActivation(dst, src)) {
        dst.particle_vertices.insert(dst.particle_vertices.end(),
                                     src.particle_vertices.begin(),src.particle_vertices.end());
        ++entries[out-1].merged;
        continue;
      }
    }
    entries[out++] = entry;
  }
  entries.resize(out);
  return before-out;
}
}  // namespace edf::native
