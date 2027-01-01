#include "native_dlss.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <stdexcept>
#if EDF_NGX_AVAILABLE
#include "native_d3d12_raw.h"
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>
#include <wrl/client.h>
#endif

REXCVAR_DEFINE_STRING(edf_dlss, "off", "EDF2027/Graphics",
    "NVIDIA DLSS on the native D3D12 renderer (off, dlaa, quality). Enable at startup.");

namespace edf::native {
namespace {
std::atomic<bool> running{false};
#if EDF_NGX_AVAILABLE
// Project identifier for this custom engine, independent of any other game.
constexpr char kProjectId[]="2984f3ce-5a60-4325-b32f-b932d916e963";
void CheckNgx(NVSDK_NGX_Result result, const char* operation) {
  if (NVSDK_NGX_FAILED(result))
    throw std::runtime_error(std::format("NGX {} failed (0x{:08x})", operation, unsigned(result)));
}
#endif
}

NativeFsrMode NativeDlssRequestedMode() {
  const std::string setting = REXCVAR_GET(edf_dlss);
  if (setting.empty() || setting == "off") return NativeFsrMode::Off;
  static std::atomic<bool> reported{false};
#if EDF_NGX_AVAILABLE
  if (setting == "dlaa") return NativeFsrMode::NativeAA;
  if (setting == "quality") return NativeFsrMode::Quality;
  if (!reported.exchange(true)) REXLOG_WARN("Unknown edf_dlss value '{}'. Use off, dlaa or quality.",setting);
#else
  if (!reported.exchange(true)) REXLOG_WARN("DLSS requested but this build was compiled without the NVIDIA SDK.");
#endif
  return NativeFsrMode::Off;
}
bool NativeDlssCompiled() {
#if EDF_NGX_AVAILABLE
  return true;
#else
  return false;
#endif
}
bool NativeDlssRunning() { return running.load(std::memory_order_relaxed); }

struct NativeDlssUpscaler::Impl {
  bool reset = true;
  std::string failed;
#if EDF_NGX_AVAILABLE
  // Native scene resolution is fixed until restart. At most two features
  // (DLAA and Quality) can live here, so switching modes never destroys an
  // in-flight command list's context or stalls the submission thread.
  struct Mode {
    NVSDK_NGX_Handle* handle = nullptr;
    NativeFsrRenderSize render{}, display{};
    std::shared_ptr<NativeBackendTexture> output, zero_motion;
  };
  Mode modes[2]{};
  Mode* current = nullptr;
  Microsoft::WRL::ComPtr<ID3D12Device> device;
  NVSDK_NGX_Parameter* params = nullptr;
  std::wstring directory, data;
  const wchar_t* paths[1]{};
  bool initialized = false;

  ~Impl() {
    for (auto& mode : modes)
      if (mode.handle) NVSDK_NGX_D3D12_ReleaseFeature(mode.handle);
    if (params) NVSDK_NGX_D3D12_DestroyParameters(params);
    if (initialized) NVSDK_NGX_D3D12_Shutdown1(device.Get());
    running.store(false,std::memory_order_relaxed);
  }
  void Init(ID3D12Device* d) {
    if (initialized) {
      if (device.Get()!=d) throw std::runtime_error("The D3D12 device changed. Restart to reinitialize DLSS.");
      return;
    }
    wchar_t path[32768]{};
    auto length=GetModuleFileNameW(nullptr,path,DWORD(std::size(path)));
    if (!length || length>=std::size(path)) throw std::runtime_error("Cannot locate the DLSS runtime directory");
    directory=std::filesystem::path(path).parent_path().wstring();
    if (!std::filesystem::is_regular_file(std::filesystem::path(directory)/L"nvngx_dlss.dll"))
      throw std::runtime_error("nvngx_dlss.dll is missing next to edf2027.exe");
    length=GetEnvironmentVariableW(L"LOCALAPPDATA",path,DWORD(std::size(path)));
    if (!length || length>=std::size(path)) throw std::runtime_error("Cannot locate local application data");
    data=(std::filesystem::path(path)/L"EDF2027"/L"NGX").wstring();
    std::filesystem::create_directories(data);
    paths[0]=directory.c_str();
    NVSDK_NGX_FeatureCommonInfo common{};
    common.PathListInfo={paths,1};
    device=d;
    CheckNgx(NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId,NVSDK_NGX_ENGINE_TYPE_CUSTOM,
                "1.0",data.c_str(),d,&common),"initialization");
    initialized=true;
    CheckNgx(NVSDK_NGX_D3D12_GetCapabilityParameters(&params),"capability query");
    int available=0;
    CheckNgx(params->Get(NVSDK_NGX_Parameter_SuperSampling_Available,&available),"Super Resolution availability");
    if (!available) throw std::runtime_error("NGX reports DLSS unavailable on this adapter and driver");
    REXLOG_INFO("EDF DLSS: NVIDIA NGX Super Resolution available on the scene device");
  }
  void Prepare(NativeRenderBackend& backend, NativeBackendRecorder& recorder,
               NativeFsrRenderSize render, NativeFsrRenderSize display) {
    auto* raw=backend.D3D12Raw();
    if (!raw || !raw->Device()) throw std::runtime_error("DLSS requires native D3D12");
    Init(raw->Device());
    const bool aa=render==display;
    auto& mode=modes[aa?0:1];
    if (mode.handle && (mode.render!=render || mode.display!=display))
      throw std::runtime_error("DLSS output dimensions changed. Restart to use the new resolution.");
    if (!mode.handle) {
      mode.render=render;
      mode.display=display;
      NativeBackendTextureDesc target{};
      target.width=display.width; target.height=display.height; target.levels=1;
      target.format=DXGI_FORMAT_R16G16B16A16_FLOAT; target.unordered_access=true;
      mode.output=backend.CreateTexture(target,{});
      target.width=render.width; target.height=render.height;
      target.format=DXGI_FORMAT_R16G16_FLOAT; target.unordered_access=false;
      mode.zero_motion=backend.CreateTexture(target,std::vector<uint8_t>(size_t(render.width)*render.height*4));
      if (!mode.output || !mode.zero_motion) throw std::runtime_error("DLSS intermediate texture allocation failed");
      NVSDK_NGX_DLSS_Create_Params options{};
      options.Feature.InWidth=render.width; options.Feature.InHeight=render.height;
      options.Feature.InTargetWidth=display.width; options.Feature.InTargetHeight=display.height;
      options.Feature.InPerfQualityValue=aa?NVSDK_NGX_PerfQuality_Value_DLAA:NVSDK_NGX_PerfQuality_Value_MaxQuality;
      options.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
        NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
      NVSDK_NGX_Result code=NVSDK_NGX_Result_Fail;
      raw->RecordRaw(recorder,{},[&](NativeD3D12RawPass& pass) {
        code=NGX_D3D12_CREATE_DLSS_EXT(pass.commands(),1,1,&mode.handle,params,&options);
      });
      CheckNgx(code,"feature creation");
      if (!mode.handle) throw std::runtime_error("NGX returned an empty feature");
      REXLOG_INFO("EDF DLSS: created {} {}x{} -> {}x{}, linear HDR, reversed depth, render-pixel motion",
        aa?"DLAA":"Quality",render.width,render.height,display.width,display.height);
    }
    if (current!=&mode) reset=true;
    current=&mode;
  }
  std::shared_ptr<NativeBackendTexture> Evaluate(NativeRenderBackend& backend, NativeBackendRecorder& recorder,
                  const NativeFsrDispatchInputs& in, NativeFsrRenderSize render, NativeFsrRenderSize display) {
    auto* raw=backend.D3D12Raw();
    if (!raw || raw->Device()!=device.Get() || !current || !current->handle ||
        current->render!=render || current->display!=display || !in.color || !in.depth || !in.depth->texture())
      throw std::runtime_error("DLSS frame resources do not match the prepared scene");
    auto* motion=in.motion?in.motion:current->zero_motion.get();
    constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    NativeD3D12RawUse resources[]={{in.color,nullptr,read},{nullptr,in.depth,read},{motion,nullptr,read},
                                  {current->output.get(),nullptr,D3D12_RESOURCE_STATE_UNORDERED_ACCESS}};
    NVSDK_NGX_Result code=NVSDK_NGX_Result_Fail;
    raw->RecordRaw(recorder,resources,[&](NativeD3D12RawPass& pass) {
      NVSDK_NGX_D3D12_DLSS_Eval_Params frame{};
      frame.Feature.pInColor=raw->Resource(*in.color);
      frame.Feature.pInOutput=raw->Resource(*current->output);
      frame.pInDepth=raw->Resource(*in.depth);
      frame.pInMotionVectors=raw->Resource(*motion);
      frame.InJitterOffsetX=in.jitter.pixel_x;
      frame.InJitterOffsetY=in.jitter.pixel_y;
      frame.InRenderSubrectDimensions={render.width,render.height};
      frame.InMVScaleX=in.motion_scale[0];
      frame.InMVScaleY=in.motion_scale[1];
      frame.InReset=in.reset || reset || !in.motion;
      frame.InPreExposure=1.f;
      frame.InExposureScale=1.f;
      frame.InFrameTimeDeltaInMsec=std::clamp(in.frame_ms,0.1f,250.f);
      code=NGX_D3D12_EVALUATE_DLSS_EXT(pass.commands(),current->handle,params,&frame);
    });
    CheckNgx(code,"feature evaluation");
    reset=false;
    running.store(true,std::memory_order_relaxed);
    return current->output;
  }
#endif
};
NativeDlssUpscaler::NativeDlssUpscaler()=default;
NativeDlssUpscaler::~NativeDlssUpscaler()=default;
void NativeDlssUpscaler::Reset() {
  if (impl_) impl_->reset=true;
  running.store(false,std::memory_order_relaxed);
}
bool NativeDlssUpscaler::Prepare(NativeRenderBackend& backend, NativeBackendRecorder& recorder,
    uint32_t width,uint32_t height,uint32_t display_width,uint32_t display_height,std::string* error) {
#if EDF_NGX_AVAILABLE
  if (!impl_) impl_=std::make_unique<Impl>();
  if (impl_->failed.empty()) {
    try {
      impl_->Prepare(backend,recorder,{width,height},{display_width,display_height});
      return true;
    } catch (const std::exception& e) {
      impl_->failed=e.what();
      Reset();
    }
  }
  if (error) *error=impl_->failed;
#else
  if (error) *error="Built without the NVIDIA DLSS SDK";
#endif
  return false;
}
std::shared_ptr<NativeBackendTexture> NativeDlssUpscaler::Dispatch(NativeRenderBackend& backend,
    NativeBackendRecorder& recorder, const NativeFsrDispatchInputs& inputs,
    const NativeFsrRenderSize& render, const NativeFsrRenderSize& display) {
#if EDF_NGX_AVAILABLE
  if (impl_) {
    try { return impl_->Evaluate(backend,recorder,inputs,render,display); }
    catch (const std::exception& e) { impl_->failed=e.what(); Reset(); throw; }
  }
#endif
  throw std::runtime_error("DLSS was not prepared for this view");
}
} // namespace edf::native
