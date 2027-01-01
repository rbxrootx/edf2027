#pragma once
#include "native_fsr.h"
#include <memory>

namespace edf::native {
// Use the existing pre-postprocess scene resolve, unjittered velocities,
// reversed depth and history tracker. Only one temporal provider at a time.
NativeFsrMode NativeDlssRequestedMode();
bool NativeDlssCompiled();
bool NativeDlssRunning();

class NativeDlssUpscaler {
 public:
  NativeDlssUpscaler();
  ~NativeDlssUpscaler();
  bool Prepare(NativeRenderBackend& backend, NativeBackendRecorder& recorder,
               uint32_t width, uint32_t height, uint32_t display_width,
               uint32_t display_height, std::string* error);
  std::shared_ptr<NativeBackendTexture> Dispatch(NativeRenderBackend& backend,
               NativeBackendRecorder& recorder, const NativeFsrDispatchInputs& inputs,
               const NativeFsrRenderSize& render, const NativeFsrRenderSize& display);
  void Reset();
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
} // namespace edf::native
