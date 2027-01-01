// The full frame's Transparent pass, NativeFullFrameTransparentPass: moved from guest_shader_bridge.cpp unchanged, with the factory
// the 821A5080 hook makes it through (host.h). The class stays local to this file.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "host.h"
#include "../../native_full_frame_effects.h"
#include "../../native_scene_cpu_window.h"
#include "../../native_transparent_plan.h"
#include "../../native_reuse.h"
#include "../../native_lock_slices.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
// The frame's one transparent sequence (sub_821A3BA0): the models' mode-1/2
// batches and the effects' filed items merged by key descending, filing order
// on ties (MergeNativeTransparentItems), after the sky and mode-0 effects.
class NativeFullFrameTransparentPass final : public edf::native::NativeFramePass {
 public:
  NativeFullFrameTransparentPass(uint8_t* base,std::shared_ptr<edf::native::NativeFullFrameModelsShared> shared)
    :reader_(base),shared_(std::move(shared)) {}
  const char* name() const override { return "transparent"; }
  void Record(edf::native::NativeFrameContext& context) override {
    using namespace edf::native;
    auto frame=std::move(shared_->transparent);
    auto effects=std::move(shared_->effects);
    auto map_effects=std::move(shared_->map_effects);
    shared_->effects.clear(); shared_->map_effects.clear();
    // clGrassMap's items (the map-effect walk's filings) into the pass's one
    // filing sequence, after the models, before or after the effects' as the
    // two managers sit on the world list.
    const auto map_base=NativeMapEffectFilingBases(shared_->map_effects_first,shared_->model_order,
      shared_->map_effect_filings,shared_->effect_filings).map_effects;
    for(auto& item:map_effects) item.order+=map_base;
    if(((!frame || frame->batches.empty()) && effects.empty() && map_effects.empty()) || !context.renderer || !native_scene_pass_camera) return;
    auto& state=State();
    // The bridge locks in short holds (NativeLockSlices): the targets, then the
    // recording in slices (RecordNativeFullFrameItemsSliced), each re-validating
    // the targets. The effects' vertices are encoded before, off the locks.
    NativeLockSlices slices(state.submissions,state.mutex);
    NativeFullFramePassTargets formats; NativeBackendViewport backend_viewport; NativeBackendScissor scissor; NativeViewportState viewport;
    decltype(ActiveTargetsLocked(state)) targets{};
    std::shared_ptr<NativeRenderBackend> backend;
    if(!slices([&] {
      targets=NativeFullFrameSceneTargetsLocked(state,context.viewport,formats,backend_viewport,scissor,viewport);
      backend=state.scene_backend;
      return state.active_scene==context.renderer && targets.count && targets.depth && backend;
    })) {
      // Every filed item of the view is dropped.
      if(NativeCoverageCensusOn())
        CoverageCensus().Add(NativeCoverageStatus::Uncovered,0,"pass:transparent","no_targets",
          (frame?frame->batches.size():0)+effects.size()+map_effects.size());
      return;
    }
    const auto report=[](const std::string& reason) { NativeFullFrameDeclined("transparent",reason); };
    // The effects' activations draw with the jittered camera under FSR.
    const auto& camera=NativeSceneDrawCamera();
    NativeFullFrameEffectCarry carry;
    const bool share=NativeEffectActivationShare();
    const size_t model_count=frame?frame->batches.size():0,effect_count=effects.size(),map_effect_count=map_effects.size();
    std::vector<NativeTransparentEntry> sequence;
    sequence.reserve(model_count+effect_count+map_effect_count);
    for(size_t i=0;i<model_count;++i) {
      const auto& batch=frame->batches[i];
      if(NativeTransparentKeyDrawn(batch.key)) sequence.push_back({batch.key,batch.order,i});
    }
    AppendNativeTransparentEffects(sequence,effects);
    AppendNativeTransparentEffects(sequence,map_effects);
    const auto combined=PrepareNativeTransparentPlan(sequence,share && NativeReuseAllowed() &&
                                                    !REXCVAR_GET(edf_native_shadow_render));
    if(share) {
      HookTiming encode(HookPhase::FrameNativeEffectEncode);
      for(const auto& entry:sequence) if(entry.effect)
        for(auto& draw:entry.effect->draws) EncodeNativeEffectDrawCalls(draw);
    }
    uint64_t effect_draws=0,effect_declined=0;
    const auto recorded=RecordNativeFullFrameItemsSliced(slices,sequence.size(),reader_,carry,
      [&] { return state.active_scene==context.renderer && state.scene_backend==backend && ActiveTargetsLocked(state)==targets; },
      [&](size_t index,const NativeSceneCpuWindow<GuestReader>& hold,NativeFullFrameEffectCarry&) {
        const auto& entry=sequence[index];
        if(entry.effect) {
          effect_draws+=RecordNativeFullFrameEffectsLocked(state,reader_,hold,entry.effect->draws,camera,viewport,formats,
            [&](const std::exception& error) { report(error.what()); effect_declined+=1+entry.merged; },
            share?&carry:nullptr);
          return;
        }
        const auto& batch=frame->batches[entry.model];
        carry.Reset();
        SceneRecorderLocked(state).SetRenderTargets({targets.colors.data(),targets.count},targets.depth);
        state.scene_renderer.Render(*state.scene_backend,batch.snapshot,batch.view,1);
        ++state.bind_generation;
        state.recorded={};
      });
    if(recorded<sequence.size()) {
      ++stale_;
      // The targets moved between two holds: the items left are not drawn.
      if(NativeCoverageCensusOn())
        CoverageCensus().Add(NativeCoverageStatus::Uncovered,0,"pass:transparent","stale",sequence.size()-recorded);
    }
    // Kept until submission (the batches' snapshots), under the locks.
    if(frame) slices([&] { state.scene_recorded_frames.push_back(std::move(frame)); });
    activations_+=carry.activations; shared_activations_+=carry.shared;
    window_items_+=effect_count; ++window_frames_;
    if(++frames_<=4 || frames_%1000==0) {
      // effect_items_mean: per frame since the last line (the load this pass carried).
      REXLOG_INFO("Native full frame transparent: frames={} model_batches={} effect_items={} map_effect_items={} merged_items={} effect_draws={} effect_declined={} combined={} "
        "effect_items_mean={:.1f} activations={} shared={} (total {}/{}) stale={} lock_slices={} lock_ms={:.3f} lock_longest_ms={:.3f}",
        frames_,model_count,effect_count,map_effect_count,sequence.size(),effect_draws,effect_declined,combined,
        double(window_items_)/double(window_frames_),carry.activations,carry.shared,activations_,shared_activations_,stale_,
        slices.slices(),NativeLockSliceMs(slices.held()),NativeLockSliceMs(slices.longest()));
      window_items_=0; window_frames_=0;
    }
  }
 private:
  const edf::native::GuestReader reader_;
  std::shared_ptr<edf::native::NativeFullFrameModelsShared> shared_;
  uint64_t frames_=0,stale_=0,activations_=0,shared_activations_=0,window_items_=0,window_frames_=0;
};
}

namespace edf::native {
std::unique_ptr<NativeFramePass> MakeNativeFullFrameTransparentPass(uint8_t* base,std::shared_ptr<NativeFullFrameModelsShared> shared) {
  return std::make_unique<NativeFullFrameTransparentPass>(base,std::move(shared));
}
}  // namespace edf::native
