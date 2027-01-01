#pragma once
#include "debris.h"
#include <bit>
#include <cstring>
#include <stdexcept>

namespace edf::physics {
// EDF's broad visibility bounds are deliberately 100 or 200 metres wide.
// Instead use the same 52-byte per-mesh records as the game's collapse
// effect (82120728 -> 821C9F60 and 821B2A10). Each record has a local
// half extent at +16, centre at +28, and rigid matrix index at +44.
// Use the layout captured for *this* registry lifetime and a checked reader.
template<class Layout,class Reader>
size_t ReadRigidDebris(const Layout& model,const Reader& reader,std::span<DebrisMesh> output) {
  if(model.meshes.size()>output.size() || model.single_world) return 0;
  size_t count=0;
  for(const auto& mesh:model.meshes) {
    if(!mesh.uploads_bone || mesh.skinned || mesh.batches.empty()) continue;
    if(!mesh.address || mesh.address>UINT32_MAX-52u) return 0;
    const auto data=reader.Bytes(mesh.address+16,32);
    auto word=[&](size_t offset) {
      uint32_t raw;
      std::memcpy(&raw,data+offset,4);
      if constexpr(std::endian::native==std::endian::little) raw=std::byteswap(raw);
      return raw;
    };
    if(word(28)!=mesh.bone) return 0;
    auto& out=output[count++];
    out.bone=mesh.bone;
    for(size_t i=0;i<3;++i) {
      out.half[i]=std::bit_cast<float>(word(i*4));
      out.centre[i]=std::bit_cast<float>(word(12+i*4));
    }
  }
  return count;
}
} // namespace edf::physics
