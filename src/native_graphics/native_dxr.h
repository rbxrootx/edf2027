#pragma once
#include "native_shadow_geometry.h"
#include "native_scene_pass_inputs.h"
#include <memory>

namespace edf::native {
bool NativeRayLightingOn();
bool NativeRayLightingSupported();
bool CheckNativeRayLighting(NativeRenderBackend& backend);
void SetNativeRayLighting(bool enabled);

struct RayLightingView {
  std::shared_ptr<NativeRenderBackend> backend;
  NativeBackendRecorder& recorder;
  NativeBackendRenderTarget& color;
  NativeBackendRenderTarget& depth;
  const NativeScenePassCamera& camera;
  NativeBackendViewport rect;
  std::span<const NativeCaster> casters;
};
void DrawNativeRayLighting(const RayLightingView& view);
}  // namespace edf::native
