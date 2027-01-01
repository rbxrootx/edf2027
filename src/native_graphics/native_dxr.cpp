#include "native_dxr.h"
#include "native_d3d12_raw.h"
#include "native_motion_history.h"
#include "d3d12_device.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <stdexcept>
#include <unordered_map>

REXCVAR_DEFINE_BOOL(edf_raytracing,false,"EDF2027/Graphics",
    "Trace direct sunlight and ambient occlusion on DXR 1.1 graphics cards");
namespace edf::native {
namespace {
std::atomic<bool> capable{false};
std::atomic<bool> fault{false};
#ifdef EDF_DXR_AVAILABLE
#include "edf_sun_vs.h"
#include "edf_sun_ps.h"
#include "edf_sun_msaa_ps.h"
using Microsoft::WRL::ComPtr;
using Address=D3D12_GPU_VIRTUAL_ADDRESS;
void Require(HRESULT hr,const char* message) {
  if(FAILED(hr)) throw std::runtime_error(std::format("{} failed ({:#x})",message,uint32_t(hr)));
}
bool Supported(ID3D12Device* device) {
  D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
  D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
  return device && SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,&options,sizeof(options))) &&
      options.RaytracingTier>=D3D12_RAYTRACING_TIER_1_1 &&
      SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL,&model,sizeof(model))) &&
      model.HighestShaderModel>=D3D_SHADER_MODEL_6_5;
}
struct Lighting {
  std::array<float,16> inverse;
  std::array<float,4> eye,rect,sun;
};
static_assert(sizeof(Lighting)==28*4);

bool MakeLighting(const RayLightingView& input,Lighting& output) {
  const NativeMotionCamera camera{NativeMotionFloats(input.camera.view),NativeMotionFloats(input.camera.projection)};
  const auto inv=NativeMotionInverse(camera.RotationViewProjection());
  const auto view=NativeMotionInverse(NativeMotionMatrixOf(camera.view));
  if(!inv || !view || input.rect.width<1 || input.rect.height<1) return false;
  // Fold z -> 1-z into the inverse in double precision. Project relative to
  // the eye so a small near plane doesn't lose all shadow precision far out.
  for(unsigned i=0;i<16;++i) output.inverse[i]=float((*inv)[i]);
  for(unsigned i=0;i<4;++i) {
    output.inverse[12+i]=float((*inv)[12+i]+(*inv)[8+i]);
    output.inverse[8+i]=float(-(*inv)[8+i]);
    output.eye[i]=float((*view)[12+i]);
  }
  const auto& r=input.rect;
  output.rect={r.x,r.y,1.f/r.width,1.f/r.height};
  output.sun={-.69f,.93f,-.48f,0};
  return std::ranges::all_of(output.inverse,[](float v){return std::isfinite(v);});
}
struct Buffer {
  ComPtr<ID3D12Resource> object;
  uint64_t bytes=0;
  Address At(uint64_t offset=0) const { return object->GetGPUVirtualAddress()+offset; }
  void Grow(NativeD3D12Device& gpu,uint64_t requested,bool scratch=false) {
    if(requested<=bytes) return;
    if(!requested || requested>128ull*1024*1024) throw std::runtime_error("DXR temporary memory limit");
    const auto size=(requested+65535)&~65535ull;
    D3D12_HEAP_PROPERTIES props{};
    props.Type=D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width=size; desc.Height=1; desc.DepthOrArraySize=1; desc.MipLevels=1;
    desc.SampleDesc.Count=1;
    desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> next;
    Require(gpu.device()->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&desc,
      scratch ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
      nullptr,IID_PPV_ARGS(&next)),"DXR buffer");
    if(object) gpu.Retire(std::move(object));
    object=std::move(next);
    bytes=size;
  }
};

struct GeometryKey {
  NativeBackendBuffer* vertex;
  NativeBackendBuffer* index;
  uint32_t first,count,stride,offset,base,index_width;
  bool operator==(const GeometryKey&) const=default;
  struct Hash {
    size_t operator()(const GeometryKey& v) const {
      return (uintptr_t(v.vertex)>>4)^(uintptr_t(v.index)*0x9e3779b9ULL)^
          (size_t(v.first)<<9)^v.count^(size_t(v.base)<<12)^v.offset;
    }
  };
};
struct Geometry {
  Address address=0;
  std::weak_ptr<const void> vertices,indices;
};
struct Renderer {
  // Keep the backend alive for fence retirement, including on a device change.
  std::shared_ptr<NativeRenderBackend> owner;
  NativeD3D12Device& gpu;
  ComPtr<ID3D12Device5> device;
  ComPtr<ID3D12RootSignature> signature;
  ComPtr<ID3D12PipelineState> pipeline;
  UINT sample_count=0;
  DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
  std::vector<Buffer> pools;
  Buffer scratch,top;
  uint64_t used=0,scratch_used=0;
  std::unordered_map<GeometryKey,Geometry,GeometryKey::Hash> bottom;
  std::vector<D3D12_RAYTRACING_INSTANCE_DESC> instances;
  uint64_t frames=0;
  unsigned built=0,dropped=0;
  uint64_t triangles=0;
  static constexpr uint64_t block=32ull*1024*1024;
  static constexpr uint64_t staging=8ull*1024*1024;
  explicit Renderer(std::shared_ptr<NativeRenderBackend> backend,NativeD3D12Device& context)
    : owner(std::move(backend)),gpu(context) {
    Require(gpu.device()->QueryInterface(IID_PPV_ARGS(&device)),"ID3D12Device5");
    bottom.reserve(1024);
    instances.reserve(4096);
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,1,0,0};
    D3D12_ROOT_PARAMETER root[3]{};
    root[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    root[0].Constants={0,0,sizeof(Lighting)/4};
    root[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
    root[1].Descriptor={0,0};
    root[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    root[2].DescriptorTable={1,&range};
    for(auto& r:root) r.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
    const D3D12_ROOT_SIGNATURE_DESC desc{3,root,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> code,error;
    Require(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&code,&error),"DXR signature");
    Require(device->CreateRootSignature(0,code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&signature)),
            "DXR root signature");
  }
  void ResetGeometry() {
    bottom.clear();
    for(auto& pool:pools) if(pool.object) gpu.Retire(std::move(pool.object));
    pools.clear();
    used=0;
  }
  ~Renderer() {
    ResetGeometry();
    if(scratch.object) gpu.Retire(std::move(scratch.object));
    if(top.object) gpu.Retire(std::move(top.object));
    if(signature) gpu.Retire(std::move(signature));
    if(pipeline) gpu.Retire(std::move(pipeline));
  }
  void Prepare(D3D12_RESOURCE_DESC color) {
    if(pipeline && color.Format==format && color.SampleDesc.Count==sample_count) return;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature=signature.Get();
    pso.VS={edf_sun_vs,sizeof(edf_sun_vs)};
    pso.PS=color.SampleDesc.Count>1 ? D3D12_SHADER_BYTECODE{edf_sun_msaa_ps,sizeof(edf_sun_msaa_ps)}
                                   : D3D12_SHADER_BYTECODE{edf_sun_ps,sizeof(edf_sun_ps)};
    pso.SampleDesc=color.SampleDesc;
    pso.SampleMask=UINT_MAX;
    pso.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets=1;
    pso.RTVFormats[0]=color.Format;
    pso.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable=TRUE;
    pso.DepthStencilState.DepthEnable=FALSE;
    pso.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
    pso.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    pso.DepthStencilState.FrontFace=pso.DepthStencilState.BackFace=
      {D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
    // Multiplication in scene-linear HDR. Leave destination alpha untouched,
    // including any coverage information the subsequent effects require.
    pso.BlendState.RenderTarget[0]={TRUE,FALSE,D3D12_BLEND_DEST_COLOR,D3D12_BLEND_ZERO,D3D12_BLEND_OP_ADD,
        D3D12_BLEND_ONE,D3D12_BLEND_ZERO,D3D12_BLEND_OP_ADD,D3D12_LOGIC_OP_NOOP,7};
    ComPtr<ID3D12PipelineState> next;
    Require(device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&next)),"DXR sunlight shader");
    if(pipeline) gpu.Retire(std::move(pipeline));
    pipeline=std::move(next);
    format=color.Format;
    sample_count=color.SampleDesc.Count;
  }
  // Multiple bottom builds may run independently when scratch ranges are
  // disjoint. Fence the shared scratch before wrapping and before building
  // the top level. This queue also owns the draw and previous frame's rays.
  void Order(ID3D12GraphicsCommandList4& list) {
    D3D12_RESOURCE_BARRIER order{};
    order.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
    list.ResourceBarrier(1,&order);
    scratch_used=0;
  }
  static uint64_t Align(uint64_t bytes) { return (bytes+255)&~255ull; }
  Address Build(NativeD3D12RawPass& pass,ID3D12GraphicsCommandList4& list,
                const NativeIndexedMesh::RetainedDraw& draw) {
    const auto data=draw.Triangles();
    if(!data.vertices || !data.indices || data.count<3 || data.count%3 || data.base<0 ||
       uint32_t(data.base)>=data.vertex_count || (data.index_width!=2 && data.index_width!=4)) return 0;
    uint32_t position=UINT32_MAX;
    for(auto& e:draw.input_layout().elements())
      if(e.slot==0 && e.semantic && std::strcmp(e.semantic,"POSITION")==0 && !e.semantic_index &&
         (e.format==DXGI_FORMAT_R32G32B32_FLOAT || e.format==DXGI_FORMAT_R32G32B32A32_FLOAT)) {
        position=e.offset;
        break;
      }
    if(position>=data.stride || data.stride-position<12 || position%4 || data.stride%4 ||
       (uint64_t(data.first)+data.count)*data.index_width>data.indices->bytes() ||
       uint64_t(data.vertex_count)*data.stride>data.vertices->bytes()) return 0;
    const GeometryKey key{data.vertices,data.indices,data.first,data.count,data.stride,position,
                          uint32_t(data.base),data.index_width};
    if(const auto it=bottom.find(key);it!=bottom.end()) {
      if(!it->second.vertices.expired() && !it->second.indices.expired()) return it->second.address;
      bottom.erase(it);
    }
    // Avoid a long synchronous build when entering a mission. Newly visible
    // meshes become casters in batches, retaining the raster pass throughout.
    if(built>=96 || triangles>240000) return 0;
    D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
    geometry.Type=D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geometry.Flags=D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    auto& mesh=geometry.Triangles;
    mesh.IndexFormat=data.index_width==2?DXGI_FORMAT_R16_UINT:DXGI_FORMAT_R32_UINT;
    mesh.IndexCount=data.count;
    mesh.VertexFormat=DXGI_FORMAT_R32G32B32_FLOAT;
    mesh.VertexCount=data.vertex_count-uint32_t(data.base);
    mesh.VertexBuffer.StrideInBytes=data.stride;
    mesh.VertexBuffer.StartAddress=pass.ReadGeometry(*data.vertices)+uint64_t(data.base)*data.stride+position;
    mesh.IndexBuffer=pass.ReadGeometry(*data.indices)+uint64_t(data.first)*data.index_width;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
    build.Inputs.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    build.Inputs.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    build.Inputs.NumDescs=1;
    build.Inputs.pGeometryDescs=&geometry;
    build.Inputs.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
    device->GetRaytracingAccelerationStructurePrebuildInfo(&build.Inputs,&info);
    const auto need=Align(info.ResultDataMaxSizeInBytes),temp=Align(info.ScratchDataSizeInBytes);
    if(!need || need>block || temp>block) return 0;
    if(pools.empty() || used+need>block) {
      if(pools.size()>=8) return 0;
      pools.emplace_back().Grow(gpu,block);
      used=0;
    }
    if(scratch_used+temp>scratch.bytes) Order(list);
    scratch.Grow(gpu,std::max(staging,temp),true);
    build.ScratchAccelerationStructureData=scratch.At(scratch_used);
    scratch_used+=temp;
    build.DestAccelerationStructureData=pools.back().At(used);
    used+=need;
    list.BuildRaytracingAccelerationStructure(&build,0,nullptr);
    ++built;
    triangles+=data.count/3;
    const auto address=build.DestAccelerationStructureData;
    bottom.emplace(key,Geometry{address,data.vertex_generation,data.index_generation});
    return address;
  }
  void Draw(const RayLightingView& input,NativeD3D12RawPass& pass,NativeD3D12RawAccess& raw,
            const Lighting& lighting) {
    ComPtr<ID3D12GraphicsCommandList4> command;
    Require(pass.commands()->QueryInterface(IID_PPV_ARGS(&command)),"ID3D12GraphicsCommandList4");
    auto& list=*command.Get();
    const auto color=raw.Resource(input.color)->GetDesc();
    auto* depth=raw.Resource(input.depth);
    const auto desc=depth->GetDesc();
    if(desc.Format!=DXGI_FORMAT_R32G8X24_TYPELESS || color.SampleDesc.Count!=desc.SampleDesc.Count ||
       color.Width!=desc.Width || color.Height!=desc.Height) throw std::runtime_error("DXR target mismatch");
    Prepare(color);
    built=dropped=0;
    triangles=0;
    instances.clear();
    // Retire stale blocks after a level change, never midway through a TLAS.
    if(frames%120==0 && bottom.size()>96) {
      size_t stale=0;
      for(const auto& entry:bottom) stale+=entry.second.vertices.expired() || entry.second.indices.expired();
      if(stale>bottom.size()/2 || (pools.size()==8 && stale)) ResetGeometry();
    }
    Order(list);
    const NativeIndexedMesh::RetainedDraw* prior=nullptr;
    Address address=0;
    for(const auto& caster:input.casters) {
      if(!caster.geometry || caster.geometry->backend()!=owner.get()) continue;
      const auto& world=caster.world;
      if(!std::ranges::all_of(world,[](float x){return std::isfinite(x) && std::abs(x)<1.e6f;})) continue;
      if(caster.geometry!=prior) {
        prior=caster.geometry;
        address=Build(pass,list,*prior);
      }
      if(!address) { ++dropped; continue; }
      D3D12_RAYTRACING_INSTANCE_DESC instance{};
      for(unsigned row=0;row<3;++row) for(unsigned col=0;col<4;++col)
        instance.Transform[row][col]=world[col*4+row];
      instance.InstanceMask=255;
      instance.Flags=D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
      instance.AccelerationStructure=address;
      instances.push_back(instance);
    }
    ++frames;
    if(frames<=5 || frames%600==0)
      REXLOG_INFO("EDF DXR: view={} {}x{} {}x MSAA, {} casters, {} skipped, {} cached meshes, {} built ({} triangles), eye={:.2f},{:.2f},{:.2f}",
                  frames,desc.Width,desc.Height,sample_count,instances.size(),dropped,bottom.size(),built,triangles,
                  lighting.eye[0],lighting.eye[1],lighting.eye[2]);
    if(instances.empty()) return;
    const auto bytes=instances.size()*sizeof(instances.front());
    const auto upload=gpu.Allocate(bytes,256);
    std::memcpy(upload.cpu,instances.data(),bytes);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
    build.Inputs.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    build.Inputs.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    build.Inputs.NumDescs=uint32_t(instances.size());
    build.Inputs.InstanceDescs=upload.gpu;
    build.Inputs.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes{};
    device->GetRaytracingAccelerationStructurePrebuildInfo(&build.Inputs,&sizes);
    if(!sizes.ResultDataMaxSizeInBytes) throw std::runtime_error("no DXR top level");
    top.Grow(gpu,std::max(uint64_t(sizes.ResultDataMaxSizeInBytes),staging/2));
    scratch.Grow(gpu,std::max(uint64_t(sizes.ScratchDataSizeInBytes),staging),true);
    build.DestAccelerationStructureData=top.At();
    build.ScratchAccelerationStructureData=scratch.At();
    Order(list);
    list.BuildRaytracingAccelerationStructure(&build,0,nullptr);
    Order(list);

    auto descriptor=gpu.AllocateViews(1);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.ViewDimension=sample_count>1?D3D12_SRV_DIMENSION_TEXTURE2DMS:D3D12_SRV_DIMENSION_TEXTURE2D;
    if(sample_count==1) view.Texture2D.MipLevels=1;
    device->CreateShaderResourceView(depth,&view,descriptor.cpu);
    auto* heap=gpu.view_heap();
    list.SetDescriptorHeaps(1,&heap);
    list.SetGraphicsRootSignature(signature.Get());
    list.SetGraphicsRoot32BitConstants(0,sizeof(lighting)/4,&lighting,0);
    list.SetGraphicsRootShaderResourceView(1,top.At());
    list.SetGraphicsRootDescriptorTable(2,descriptor.gpu);
    list.SetPipelineState(pipeline.Get());
    const auto rtv=pass.ColorView(input.color);
    list.OMSetRenderTargets(1,&rtv,FALSE,nullptr);
    const auto& r=input.rect;
    const D3D12_VIEWPORT viewport{r.x,r.y,r.width,r.height,0.f,1.f};
    const D3D12_RECT rect{LONG(r.x),LONG(r.y),LONG(std::ceil(r.x+r.width)),LONG(std::ceil(r.y+r.height))};
    list.RSSetViewports(1,&viewport);
    list.RSSetScissorRects(1,&rect);
    list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list.DrawInstanced(3,1,0,0);
  }
};
#endif
}  // namespace

bool CheckNativeRayLighting(NativeRenderBackend& backend) {
  bool available=false;
#ifdef EDF_DXR_AVAILABLE
  if(auto* raw=backend.D3D12Raw()) available=Supported(raw->Device());
#endif
  capable.store(available);
  REXLOG_INFO("EDF DXR: inline ray queries {} on {}, requested={}",
    available?"available":"unavailable",backend.name(),REXCVAR_GET(edf_raytracing));
  return available;
}
bool NativeRayLightingSupported() { return capable.load() && !fault.load(); }
bool NativeRayLightingOn() { return NativeRayLightingSupported() && REXCVAR_GET(edf_raytracing); }
void SetNativeRayLighting(bool enabled) {
  rex::cvar::SetFlagByName("edf_raytracing",enabled?"true":"false");
}

void DrawNativeRayLighting(const RayLightingView& input) {
#ifdef EDF_DXR_AVAILABLE
  auto* raw=input.backend->D3D12Raw();
  if(!raw || !input.depth.texture() || input.casters.empty() || !NativeRayLightingOn()) return;
  Lighting lighting;
  if(!MakeLighting(input,lighting)) return;
  const NativeD3D12RawUse resources[]={{nullptr,&input.color,D3D12_RESOURCE_STATE_RENDER_TARGET},
                                       {nullptr,&input.depth,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE}};
  try {
    raw->RecordRaw(input.recorder,resources,[&](NativeD3D12RawPass& pass) {
      // Scene submissions serialize access. No second device or queue.
      static std::unique_ptr<Renderer> renderer;
      if(!renderer || renderer->owner!=input.backend)
        renderer=std::make_unique<Renderer>(input.backend,pass.gpu());
      renderer->Draw(input,pass,*raw,lighting);
    });
  } catch(const std::exception& e) {
    fault.store(true);
    REXLOG_WARN("EDF DXR: disabling ray lighting after a render failure ({})",e.what());
  }
#endif
}
}  // namespace edf::native
