#include "wing_model.h"
#include "wing_motion.h"
#include "host.h"
#include "../../../wing_diver.h"
#include "../../bridge/bridge_helpers.h"
#include "../../d3d11_texture.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <rex/logging.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <memory>
#include <numbers>
#include <mutex>
#include <unordered_map>
#include <stdexcept>
#include <vector>
namespace edf::native { namespace {
using Microsoft::WRL::ComPtr;
struct Vertex {float x,y,z,nx,ny,nz,u,v;};
struct Section {uint32_t first,count,base,texture;};
constexpr char shader[]=R"(
cbuffer Camera : register(b0) {row_major float4x4 mvp;};
Texture2D diffuse : register(t0);
SamplerState filtering : register(s0);
struct V {float3 p:POSITION;float3 n:NORMAL;float2 uv:TEXCOORD0;};
struct O {float4 p:SV_POSITION;float3 n:TEXCOORD0;float2 uv:TEXCOORD1;};
O VS(V v) {O o;o.p=mul(float4(v.p,1),mvp);o.n=v.n;o.uv=v.uv;return o;}
float4 PS(O o):SV_TARGET {float l=saturate(dot(normalize(o.n),normalize(float3(.4,.8,.5))));return float4(diffuse.Sample(filtering,o.uv).rgb*(.42+.58*l),1);}
)";
uint16_t U16(const uint8_t* p) {return uint16_t(p[0])|(uint16_t(p[1])<<8);}
uint32_t U32(const uint8_t* p) {return uint32_t(U16(p))|(uint32_t(U16(p+2))<<16);}
float F32(const uint8_t* p) {return std::bit_cast<float>(U32(p));}
std::string MapName(const std::vector<uint8_t>& b,size_t at){
  std::string value;
  for(size_t i=at;i<b.size()&&value.size()<80;++i){
    if(!b[i])break;
    if(b[i]<32||b[i]>126)return {};
    value.push_back(char(std::tolower(b[i])));
  }
  return value;
}
float Half(uint16_t v) {
  uint32_t sign=uint32_t(v&0x8000)<<16,e=(v>>10)&31,m=v&1023,w;
  if(e==31) w=sign|0x7f800000|(m<<13);
  else if(e) w=sign|((e+112)<<23)|(m<<13);
  else if(!m) w=sign;
  else {e=113;while(!(m&1024)){m<<=1;--e;}w=sign|(e<<23)|((m&1023)<<13);}
  return std::bit_cast<float>(w);
}
ComPtr<ID3DBlob> Compile(const char* entry,const char* target) {
  ComPtr<ID3DBlob> code,error;
  if(FAILED(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,entry,target,0,0,&code,&error)))
    throw std::runtime_error(std::string("Wing shader: ")+(error?static_cast<const char*>(error->GetBufferPointer()):"unknown"));
  return code;
}
struct Cache {
  const NativeRenderBackend* backend=nullptr;
  const wing::ModelAsset* source=nullptr;
  std::unique_ptr<NativeBackendBuffer> vertex,index;
  ComPtr<ID3DBlob> vs,ps;
  std::vector<Section> sections;
  std::vector<std::shared_ptr<NativeBackendTexture>> textures;
  NativeBackendSampler* sampler=nullptr;
  std::unique_ptr<WingMotion> motion;
  std::vector<WingSkinVertex> skin;
  std::vector<std::array<float,8>> bind_vertices;
  int idle_clip=-1,walk_clip=-1,run_clip=-1,fly_clip=-1;
  int right_hand=-1;
  void Load(NativeRenderBackend& gpu,const wing::ModelAsset& asset,bool animated=true) {
    vertex.reset();index.reset();sections.clear();textures.clear();skin.clear();bind_vertices.clear();
    motion.reset();idle_clip=walk_clip=run_clip=fly_clip=right_hand=-1;backend=nullptr;source=nullptr;
    std::vector<Vertex> verts;std::vector<uint16_t> indices;
    const auto& b=asset.bytes;
    if(b.size()<48)throw std::runtime_error("truncated Wing MDB header");
    const size_t mat_table=U32(b.data()+36),mat_count=U32(b.data()+32);
    if(mat_count!=asset.layout.shaders.size()||mat_table>b.size()||mat_count>(b.size()-mat_table)/32)
      throw std::runtime_error("invalid Wing MDB material table");
    std::vector<uint32_t> diffuse_by_material(mat_count,0);
    for(size_t material=0;material<mat_count;++material){
      const auto base=mat_table+material*32;
      const size_t offset=U32(b.data()+base+20),count=U32(b.data()+base+24);
      if(offset>b.size()-base||count>(b.size()-base-offset)/28)throw std::runtime_error("invalid Wing MDB material textures");
      int best=-100;
      for(size_t i=0;i<count;++i){
        const auto record=base+offset+i*28;
        const auto tex=U32(b.data()+record),name_offset=U32(b.data()+record+4);
        if(tex>=asset.textures.size()||name_offset>=b.size()-record)continue;
        const auto name=MapName(b,record+name_offset);
        int score=0;
        for(const auto* good:{"diffuse","color","albedo","base"})if(name.find(good)!=std::string::npos)score+=10;
        for(const auto* bad:{"normal","bump","spec","rough","metal","emiss","mask"})if(name.find(bad)!=std::string::npos)score-=10;
        if(score>best){best=score;diffuse_by_material[material]=tex;}
      }
      if(count) REXLOG_INFO("Wing MDB material {} shader={} diffuse={} ({})",material,
        asset.layout.shaders[material],diffuse_by_material[material],
        asset.layout.textures.at(diffuse_by_material[material]));
    }
    for(const auto& data:asset.textures){
      if(data.empty()){textures.push_back({});continue;}
      try{textures.push_back(CreateNativeDdsTexture(gpu,data).backend);}
      catch(const std::exception& e){REXLOG_WARN("Wing MDB DDS unavailable: {}",e.what());textures.push_back({});}
    }
    NativeBackendSamplerDesc sampler_desc{};
    sampler_desc.u=sampler_desc.v=NativeBackendAddress::Wrap;
    sampler_desc.w=NativeBackendAddress::Clamp;
    sampler=&gpu.CreateSampler(sampler_desc);
    for(const auto& part:asset.layout.parts) {
      auto offset=[&](std::string_view name){for(const auto& field:part.layout)
        if(field.semantic==name && field.format==7)return field.offset;
        throw std::runtime_error("unsupported Wing MDB vertex layout");};
      const auto p=offset("position"),n=offset("normal");
      size_t weight=0,joints=0;bool has_weight=false,has_joints=false;
      for(const auto& field:part.layout){
        if(field.semantic=="BLENDWEIGHT"&&field.format==1){weight=field.offset;has_weight=true;}
        if(field.semantic=="BLENDINDICES"&&field.format==21){joints=field.offset;has_joints=true;}
      }
      size_t uv=0;bool has_uv=false;
      for(const auto& field:part.layout)if(field.semantic=="texcoord"&&field.format==12){uv=field.offset;has_uv=true;break;}
      if(p+8>part.stride||n+8>part.stride||!has_uv||uv+8>part.stride||
         (animated&&(!has_weight||weight+16>part.stride||!has_joints||joints+4>part.stride))||
         part.vertices>65535||part.indices>65535)
        throw std::runtime_error("invalid Wing MDB mesh extent");
      sections.push_back({uint32_t(indices.size()),part.indices,uint32_t(verts.size()),diffuse_by_material.at(part.material)});
      for(uint32_t i=0;i<part.vertices;++i) {
        const auto* b=asset.bytes.data()+part.vertex_data+size_t(i)*part.stride;
        Vertex v{Half(U16(b+p)),Half(U16(b+p+2)),Half(U16(b+p+4)),
          Half(U16(b+n)),Half(U16(b+n+2)),Half(U16(b+n+4)),F32(b+uv),F32(b+uv+4)};
        if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.z))
          throw std::runtime_error("invalid Wing MDB vertex");
        verts.push_back(v);
        if(animated){
          WingSkinVertex influence;
          for(size_t k=0;k<4;++k){influence.weights[k]=F32(b+weight+k*4);influence.joints[k]=b[joints+k];}
          skin.push_back(influence);
        }
        bind_vertices.push_back({v.x,v.y,v.z,v.nx,v.ny,v.nz,v.u,v.v});
      }
      for(uint32_t i=0;i<part.indices;++i)
        indices.push_back(U16(asset.bytes.data()+part.index_data+size_t(i)*2));
    }
    if(verts.empty()||indices.empty())throw std::runtime_error("empty Wing MDB geometry");
    if(animated&&!asset.motion_bytes.empty()){
      const auto motion=content::InspectMotion(asset.motion_bytes);
      REXLOG_INFO("Wing MDB animation source: {} original clips, {} tracks",motion.clips.size(),motion.tracks);
      unsigned listed=0;
      for(const auto& clip:motion.clips){
        if(!clip.name.empty() && (listed<18 || clip.name.find("run")!=std::string::npos ||
          clip.name.find("fly")!=std::string::npos || clip.name.find("move")!=std::string::npos)){
          if(listed++<38)REXLOG_INFO("Wing MDB animation clip: {} frames={} seconds={:.2f}",clip.name,clip.frames,clip.seconds);
        }
      }
      try{
        this->motion=std::make_unique<WingMotion>(asset);
        const auto hand=std::find(asset.layout.bones.begin(),asset.layout.bones.end(),"te_r");
        if(hand!=asset.layout.bones.end())right_hand=int(hand-asset.layout.bones.begin());
        for(size_t i=0;i<this->motion->clips().size();++i){
          const auto& name=this->motion->clips()[i].name;
          if(name=="stand_hand")idle_clip=int(i);
          if(name=="walk_f_hand")walk_clip=int(i);
          if(name=="run_f_hand")run_clip=int(i);
          if(name=="fly_neutral_hand")fly_clip=int(i);
        }
        REXLOG_INFO("Wing MDB skinning ready: idle={} walk={} run={} fly={} right_hand={} weighted vertices={}",
          idle_clip,walk_clip,run_clip,fly_clip,right_hand,skin.size());
      }catch(const std::exception& e){REXLOG_WARN("Wing MDB animation disabled: {}",e.what());}
    }
    std::array<float,3> lo{INFINITY,INFINITY,INFINITY},hi{-INFINITY,-INFINITY,-INFINITY};
    for(const auto& v:verts){
      lo[0]=std::min(lo[0],v.x);lo[1]=std::min(lo[1],v.y);lo[2]=std::min(lo[2],v.z);
      hi[0]=std::max(hi[0],v.x);hi[1]=std::max(hi[1],v.y);hi[2]=std::max(hi[2],v.z);
    }
    NativeBackendBufferDesc vd{};vd.bytes=verts.size()*sizeof(Vertex);vd.vertex=true;
    vertex=gpu.CreateBuffer(vd,{reinterpret_cast<const uint8_t*>(verts.data()),vd.bytes});
    NativeBackendBufferDesc id{};id.bytes=indices.size()*2;id.index=true;
    index=gpu.CreateBuffer(id,{reinterpret_cast<const uint8_t*>(indices.data()),id.bytes});
    vs=Compile("VS","vs_5_0");ps=Compile("PS","ps_5_0");backend=&gpu;source=&asset;
    REXLOG_INFO("Wing MDB GPU upload: {} archive vertices, {} triangles, {} meshes; bounds {:.2f},{:.2f},{:.2f} to {:.2f},{:.2f},{:.2f}",
      verts.size(),indices.size()/3,sections.size(),lo[0],lo[1],lo[2],hi[0],hi[1],hi[2]);
  }
};
Cache& Mesh(){static Cache value;return value;}
Cache& WeaponMesh(){static Cache value;return value;}
struct WeaponAssets {
  const content::Catalog* catalog=nullptr;
  std::unordered_map<std::string,std::shared_ptr<wing::ModelAsset>> models;
  std::shared_ptr<const wing::ModelAsset> Get(const content::Catalog& source,std::string_view name){
    if(catalog!=&source){models.clear();catalog=&source;}
    const auto it=models.find(std::string(name));
    if(it!=models.end())return it->second;
    const auto* record=source.Find(name);
    if(!record||record->kind!=content::Kind::Model)throw std::runtime_error("Wing weapon MDB missing from archive");
    auto model=std::make_shared<wing::ModelAsset>();
    model->bytes=source.Read(*record);
    model->layout=content::InspectModel(model->bytes);
    if(model->layout.bones.size()>1){
      const auto base=U32(model->bytes.data()+20)+192+32;
      if(base+64<=model->bytes.size())
        REXLOG_INFO("Wing weapon MDB bone rest: {} origin={:.2f},{:.2f},{:.2f} X={:.2f},{:.2f},{:.2f} Z={:.2f},{:.2f},{:.2f}",
          name,F32(model->bytes.data()+base+48),F32(model->bytes.data()+base+52),F32(model->bytes.data()+base+56),
          F32(model->bytes.data()+base),F32(model->bytes.data()+base+4),F32(model->bytes.data()+base+8),
          F32(model->bytes.data()+base+32),F32(model->bytes.data()+base+36),F32(model->bytes.data()+base+40));
    }
    for(const auto& texture:model->layout.textures){
      auto same=[](std::string_view a,std::string_view b){
        if(a.size()!=b.size())return false;
        for(size_t i=0;i<a.size();++i)if(std::tolower(static_cast<unsigned char>(a[i]))!=
          std::tolower(static_cast<unsigned char>(b[i])))return false;
        return true;
      };
      const auto found=std::find_if(source.records.begin(),source.records.end(),[&](const auto& candidate){
        return candidate.source==record->source&&candidate.group==record->group&&
          candidate.kind==content::Kind::Texture&&same(candidate.name,texture);
      });
      model->textures.push_back(found==source.records.end()?std::vector<uint8_t>{}:source.Read(*found));
    }
    REXLOG_INFO("Wing weapon MDB loaded: {} vertices={} triangles={} textures={}",name,
      model->layout.vertices,model->layout.triangles,model->textures.size());
    models.emplace(std::string(name),model);
    return model;
  }
};
WeaponAssets& Weapons(){static WeaponAssets value;return value;}
std::array<float,16> Transform(const wing::Pose& pose,const NativeScenePassCamera& camera){
  const float c=std::cos(pose.yaw+std::numbers::pi_v<float>),s=std::sin(pose.yaw+std::numbers::pi_v<float>);
  const std::array<float,16> world{c,0,-s,0,0,1,0,0,s,0,c,0,pose.x,pose.y,pose.z,1};
  std::array<float,16> result{};
  for(size_t r=0;r<4;++r)for(size_t col=0;col<4;++col)for(size_t k=0;k<4;++k)
    result[r*4+col]+=world[r*4+k]*std::bit_cast<float>(camera.view_projection[k*4+col]);
  return result;
}
std::array<float,16> Multiply(const std::array<float,16>& a,const std::array<float,16>& b){
  std::array<float,16> result{};
  for(size_t r=0;r<4;++r)for(size_t col=0;col<4;++col)for(size_t k=0;k<4;++k)
    result[r*4+col]+=a[r*4+k]*b[k*4+col];
  return result;
}
} // namespace
std::array<uint32_t,2> DrawWingArchiveModel(NativeFrameContext& context){
  std::array<uint32_t,2> replaced{};
  auto asset=wing::LoadedModel();
  if(!asset||!native_scene_pass_camera||!context.inputs.registry||!context.view.scene)return replaced;
  std::array<wing::Pose,2> poses{};std::array<unsigned,2> seats{};unsigned count=0;
  for(unsigned seat=0;seat<2;++seat)if(wing::ActiveSeat(seat)){
    auto pose=wing::ReadPose(seat);
    if(!pose.object)continue;
    bool registered=false;
    for(const auto& row:context.inputs.registry->entries)
      if(row&&row->object==pose.object&&row->type&&row->type->vtable==0x8200479c){registered=true;break;}
    if(registered){poses[count]=pose;seats[count]=seat;replaced[count]=pose.object;++count;}
  }
  if(!count){static bool logged=false;if(!logged){logged=true;REXLOG_WARN("Wing MDB replacement waiting for matching player render entry");}return {};}
  auto& state=State();std::lock_guard submission(state.submissions);std::lock_guard lock(state.mutex);
  if(!state.scene_backend||state.active_scene!=context.renderer)return {};
  try{
    auto& backend=*state.scene_backend;auto& mesh=Mesh();
    if(mesh.backend!=&backend||mesh.source!=asset.get())mesh.Load(backend,*asset);
    const auto targets=ActiveTargetsLocked(state);if(!targets.count||!targets.colors[0])return {};
    static constexpr NativeBackendInputElement layout[]{
      {"POSITION",0,6,0,0,false,0},{"NORMAL",0,6,0,12,false,0},{"TEXCOORD",0,16,0,24,false,0}};
    NativeBackendPipelineDesc desc{};
    desc.vertex={static_cast<const uint8_t*>(mesh.vs->GetBufferPointer()),mesh.vs->GetBufferSize()};
    desc.pixel={static_cast<const uint8_t*>(mesh.ps->GetBufferPointer()),mesh.ps->GetBufferSize()};
    desc.vertex_id=0x50414c4557494e47ull;desc.pixel_id=0x50414c4557494e48ull;
    desc.input_layout=layout;desc.input_layout_id=0x50414c4557494e49ull;
    desc.state={0x10001,0x66,0,0,15,0};desc.render_targets=targets.count;
    desc.rtv_format=targets.rtv_format;desc.dsv_format=targets.dsv_format;desc.sample_count=targets.samples;
    auto& pipeline=backend.CreatePipeline(desc);auto& recorder=SceneRecorderLocked(state);
    recorder.SetRenderTargets({targets.colors.data(),targets.count},targets.depth);
    recorder.SetPipeline(pipeline);
    recorder.SetIndexBuffer(*mesh.index,NativeBackendIndexFormat::Uint16,0);
    recorder.SetSampler(NativeBackendStage::Pixel,0,mesh.sampler);
    for(unsigned i=0;i<count;++i){
      auto transform=Transform(poses[i],*native_scene_pass_camera);
      recorder.SetConstants(NativeBackendStage::Vertex,0,{reinterpret_cast<const uint8_t*>(transform.data()),sizeof(transform)});
      int clip=mesh.idle_clip;
      if(poses[i].thrust||poses[i].airborne)clip=mesh.fly_clip;
      else if(std::hypot(poses[i].vx,poses[i].vz)>.12f)clip=mesh.run_clip;
      else if(std::hypot(poses[i].vx,poses[i].vz)>.03f)clip=mesh.walk_clip;
      std::vector<std::array<float,8>> animated;
      std::vector<std::array<float,16>> bone_world;
      if(clip>=0&&mesh.motion&&mesh.motion->Skin(uint32_t(clip),float(poses[i].tick)/60.f,
          mesh.skin,mesh.bind_vertices,animated,&bone_world)){
        recorder.SetTransientVertices(0,{reinterpret_cast<const uint8_t*>(animated.data()),animated.size()*sizeof(animated[0])},sizeof(Vertex));
        static uint64_t animated_frames=0;
        static std::vector<uint32_t> logged_clips;
        if(logged_clips.size()!=mesh.motion->clips().size())logged_clips.assign(mesh.motion->clips().size(),0);
        const bool sample=logged_clips[clip]++==0;
        if(++animated_frames==1||animated_frames%1000==0||sample){
          double sum_squares=0;float max_distance=0;
          for(size_t v=0;v<animated.size();++v){
            const auto& a=animated[v];const auto& b=mesh.bind_vertices[v];
            const float dx=a[0]-b[0],dy=a[1]-b[1],dz=a[2]-b[2];
            const float distance=std::sqrt(dx*dx+dy*dy+dz*dz);
            sum_squares+=double(distance)*distance;
            max_distance=std::max(max_distance,distance);
          }
          REXLOG_INFO("Wing MDB animation submitted: clip={} frames={} seat={} vertices={} RMS displacement={:.3f}m max displacement={:.3f}m transient buffer recorded=yes",
            mesh.motion->clips()[clip].name,animated_frames,i,animated.size(),
            std::sqrt(sum_squares/double(animated.size())),max_distance);
        }
      }else recorder.SetVertexBuffer(0,*mesh.vertex,sizeof(Vertex),0);
      for(const auto& section:mesh.sections){
        auto* image=section.texture<mesh.textures.size()?mesh.textures[section.texture].get():nullptr;
        recorder.SetTexture(NativeBackendStage::Pixel,0,image);
        recorder.DrawIndexed(section.count,section.first,int32_t(section.base));
      }
      // The EDF 4.1 equipment MDB is rigid and follows the same animated
      // right-hand bone as the archived pilot. A weapon decode/draw failure
      // never rolls back the successfully submitted character replacement.
      if(mesh.right_hand>=0&&size_t(mesh.right_hand)<bone_world.size())try{
        const auto catalog=wing::MountedCatalog();
        const auto hud=wing::ReadSuit(seats[i]);
        if(catalog&&hud.slot<2){
          const auto equipment=wing::Deployment(seats[i]);
          const auto& name=equipment[hud.slot].model;
          if(!name.empty()){
            const auto source=Weapons().Get(*catalog,name);
            auto& weapon=WeaponMesh();
            if(weapon.backend!=&backend||weapon.source!=source.get())weapon.Load(backend,*source,false);
            auto weapon_desc=desc;
            weapon_desc.vertex={static_cast<const uint8_t*>(weapon.vs->GetBufferPointer()),weapon.vs->GetBufferSize()};
            weapon_desc.pixel={static_cast<const uint8_t*>(weapon.ps->GetBufferPointer()),weapon.ps->GetBufferSize()};
            recorder.SetPipeline(backend.CreatePipeline(weapon_desc));
            // The archived rigid weapon's barrel is +Z. PaleWing's te_r +Z
            // points up, while te_r +X follows the character's aim forward.
            // Keep the MDB grip origin at te_r, with no fabricated geometry.
            constexpr std::array<float,16> grip{
              0,0,-1,0, 0,1,0,0, 1,0,0,0, 0,0,0,1};
            const auto weapon_to_pilot=Multiply(grip,bone_world[size_t(mesh.right_hand)]);
            const auto attached=Multiply(weapon_to_pilot,transform);
            recorder.SetConstants(NativeBackendStage::Vertex,0,
              {reinterpret_cast<const uint8_t*>(attached.data()),sizeof(attached)});
            recorder.SetIndexBuffer(*weapon.index,NativeBackendIndexFormat::Uint16,0);
            recorder.SetVertexBuffer(0,*weapon.vertex,sizeof(Vertex),0);
            recorder.SetSampler(NativeBackendStage::Pixel,0,weapon.sampler);
            for(const auto& section:weapon.sections){
              auto* image=section.texture<weapon.textures.size()?weapon.textures[section.texture].get():nullptr;
              recorder.SetTexture(NativeBackendStage::Pixel,0,image);
              recorder.DrawIndexed(section.count,section.first,int32_t(section.base));
            }
            static std::string last_weapon;
            if(last_weapon!=name){last_weapon=name;
              const auto& hand=bone_world[size_t(mesh.right_hand)];
              REXLOG_INFO("Wing weapon MDB attached: {} seat={} hand={} model-space origin={:.2f},{:.2f},{:.2f} axes X={:.2f},{:.2f},{:.2f} Y={:.2f},{:.2f},{:.2f} Z={:.2f},{:.2f},{:.2f}",
                name,seats[i],mesh.right_hand,hand[12],hand[13],hand[14],
                hand[0],hand[1],hand[2],hand[4],hand[5],hand[6],hand[8],hand[9],hand[10]);}
            recorder.SetPipeline(pipeline);
            recorder.SetIndexBuffer(*mesh.index,NativeBackendIndexFormat::Uint16,0);
            recorder.SetSampler(NativeBackendStage::Pixel,0,mesh.sampler);
          }
        }
      }catch(const std::exception& e){
        static bool warned=false;
        if(!warned){warned=true;REXLOG_WARN("Wing weapon MDB unavailable: {}",e.what());}
        recorder.SetPipeline(pipeline);
        recorder.SetIndexBuffer(*mesh.index,NativeBackendIndexFormat::Uint16,0);
        recorder.SetSampler(NativeBackendStage::Pixel,0,mesh.sampler);
      }
    }
    ++state.bind_generation;state.recorded={};
    static uint64_t draws=0;if(++draws==1||draws%1000==0)
      REXLOG_INFO("Wing MDB replacement: frames={} pilots={} Ranger bases suppressed={}",draws,count,count);
    return replaced;
  }catch(const std::exception& e){static bool logged=false;if(!logged){logged=true;REXLOG_ERROR("Wing MDB replacement failed: {}",e.what());}return {};}
}
} // namespace edf::native
