#pragma once
#include "native_scene.h"
#include <vector>

namespace edf::native {
// Scope limited to the opaque models and world of a single native view. The
// scene submission lock pins these draw generations until the list is flushed.
struct NativeCaster {
  const NativeIndexedMesh::RetainedDraw* geometry;
  NativeSceneMatrix world;
};
inline thread_local std::vector<NativeCaster>* native_shadow_casters=nullptr;
struct NativeShadowCapture {
  std::vector<NativeCaster>* prior=native_shadow_casters;
  explicit NativeShadowCapture(std::vector<NativeCaster>* dst) { native_shadow_casters=dst; }
  ~NativeShadowCapture() { native_shadow_casters=prior; }
};
}  // namespace edf::native
