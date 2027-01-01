#include "native_graphics/native_full_frame_models.h"
#include "native_graphics/d3d11_backend.h"
#include "native_graphics/d3d12_backend.h"
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <cmath>
#include <functional>
#include <algorithm>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <vector>

using namespace edf::native;
namespace {
void Require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
using C=NativeFullFrameModelCull;
constexpr float kSide=0.70710678f;
// Identity view, d=z (depth scale -1), near 1, far 100000, 90-degree side
// planes x-z / -x-z / y-z / -y-z scaled by 1/sqrt(2).
NativeFullFrameModelCamera MakeCamera() {
  NativeFullFrameModelCamera camera;
  auto& view=camera.visibility;
  view.matrix={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
  view.depth_scale=-1;
  auto& f=view.frustum;
  f[8]=kSide; f[10]=-kSide; f[12]=-kSide; f[14]=-kSide;
  f[17]=kSide; f[18]=-kSide; f[21]=-kSide; f[22]=-kSide;
  f[24]=1; f[25]=100000;
  camera.key_scale=1; camera.key_offset=0;
  return camera;
}
NativeModelBatchLayout Batch(uint32_t address,std::vector<uint32_t> passes) {
  NativeModelBatchLayout batch; batch.address=address; batch.passes=std::move(passes); return batch;
}
std::shared_ptr<const NativeModelLayout> Layout(uint32_t node,bool skinned,uint32_t bones,
    std::vector<NativeModelMeshLayout> meshes) {
  auto layout=std::make_shared<NativeModelLayout>();
  layout->instance=node+0x10000; layout->node=node; layout->skinned=skinned; layout->bones=bones;
  layout->meshes=std::move(meshes);
  return layout;
}
NativeModelMeshLayout Mesh(uint32_t bone,bool skinned,bool uploads,std::vector<NativeModelBatchLayout> batches) {
  NativeModelMeshLayout mesh; mesh.bone=bone; mesh.skinned=skinned; mesh.uploads_bone=uploads; mesh.batches=std::move(batches);
  return mesh;
}
std::shared_ptr<const std::vector<NativePoseMatrix>> Pose(size_t bones) {
  auto pose=std::make_shared<std::vector<NativePoseMatrix>>(bones);
  for(size_t b=0;b<bones;++b) for(size_t i=0;i<16;++i) (*pose)[b][i]=float(b*100+i);
  return pose;
}
const NativeRenderClass kPlain{0x82000000,"plain",NativeRenderPoseCadence::Tick,NativeRenderLodKind::None};
const NativeRenderClass kCharacter{0x82000100,"character",NativeRenderPoseCadence::Tick,NativeRenderLodKind::Character};
const NativeRenderClass kFieldParts{0x82000200,"fieldparts",NativeRenderPoseCadence::Tick,NativeRenderLodKind::FieldParts};
const NativeRenderClass kBroken{NativeBrokenObject::vtable,"clBrokenObject",NativeRenderPoseCadence::Frame,NativeRenderLodKind::None,384,428};
// A one-bone rigid model with one batch and one pass: node, batch and pass
// addresses identify the model resource and material.
std::shared_ptr<NativeRenderEntry> Entry(uint32_t object,std::array<float,3> centre,float radius=1,
    std::shared_ptr<const NativeModelLayout> layout=nullptr) {
  auto entry=std::make_shared<NativeRenderEntry>();
  entry->object=object; entry->type=&kPlain;
  entry->centre={centre[0],centre[1],centre[2],1};
  entry->radius=radius; entry->cull_distance=10000;
  if(!layout) layout=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000})})});
  entry->models.push_back({layout->instance,layout});
  entry->pose=Pose(layout->bones);
  return entry;
}
void Visibility() {
  const auto camera=MakeCamera();
  const auto& view=camera.visibility;
  {
    auto entry=Entry(1,{0,0,100});
    const auto result=ClassifyNativeFullFrameModel(*entry,view);
    Require(result && result.sphere==1 && result.depth==100 && result.centre[2]==100,"inside entry is accepted");
    entry->hidden=true;
    Require(ClassifyNativeFullFrameModel(*entry,view).cull==C::Hidden,"hidden entry is rejected");
    entry->hidden=false; entry->mode=3;
    Require(ClassifyNativeFullFrameModel(*entry,view).cull==C::Mode,"unsupported sort mode is rejected");
  }
  {
    auto entry=Entry(2,{0,0,600}); entry->cull_distance=500;
    Require(ClassifyNativeFullFrameModel(*entry,view).cull==C::Distance,"entry past its cull distance is rejected");
    entry->cull_distance=600;
    Require(bool(ClassifyNativeFullFrameModel(*entry,view)),"cull distance compares strictly greater");
  }
  {
    auto entry=Entry(3,{500,0,100});
    Require(ClassifyNativeFullFrameModel(*entry,view).cull==C::Frustum,"entry outside a side plane is rejected by the sphere");
    auto behind=Entry(4,{0,0,-50});
    Require(ClassifyNativeFullFrameModel(*behind,view).cull==C::Frustum,"entry before the near plane is rejected");
  }
  {
    // Partial sphere (x-z=5 against radius 10) whose small box lies wholly
    // outside the right plane: the box test rejects it.
    auto entry=Entry(5,{105,0,100},10);
    entry->axes={0.1f,0,0,0, 0,0.1f,0,0, 0,0,0.1f,0};
    const auto result=ClassifyNativeFullFrameModel(*entry,view);
    Require(result.sphere==2 && result.box==0 && result.cull==C::Box,"partial sphere with an outside box is rejected");
    // The same sphere with a box reaching inside the frustum is drawn.
    entry->axes={10,0,0,0, 0,1,0,0, 0,0,1,0};
    const auto partial=ClassifyNativeFullFrameModel(*entry,view);
    Require(partial && partial.sphere==2 && partial.box==2,"partial sphere with a straddling box is accepted");
  }
  {
    // Plan counts each rejection.
    NativeRenderRegistrySnapshot snapshot;
    auto hidden=Entry(1,{0,0,100}); hidden->hidden=true;
    auto distant=Entry(2,{0,0,20000});
    auto out=Entry(3,{500,0,100});
    auto box=Entry(4,{105,0,100},10); box->axes={0.1f,0,0,0, 0,0.1f,0,0, 0,0,0.1f,0};
    auto posed=Entry(5,{0,0,100}); posed->pose=Pose(3);
    auto good=Entry(6,{0,0,100});
    for(auto& entry:{hidden,distant,out,box,posed,good}) snapshot.entries.push_back(entry);
    const auto plan=PlanNativeFullFrameModels(snapshot,camera);
    Require(plan.stats.entries==6 && plan.stats.hidden==1 && plan.stats.distance==1 && plan.stats.frustum==1 &&
      plan.stats.box==1 && plan.stats.no_pose==1 && plan.opaque.size()==1 && plan.opaque[0].entry==good.get(),
      "plan routes every rejection");
  }
}
void WingArchiveReplacement() {
  NativeRenderRegistrySnapshot snapshot;
  auto pilot=Entry(101,{0,0,100});
  auto ranger=Entry(202,{1,0,100});
  pilot->attachments.push_back({{pilot->models[0].instance,pilot->models[0].layout},0,pilot->pose});
  pilot->attachments.push_back({{pilot->models[0].instance,pilot->models[0].layout},0,pilot->pose});
  snapshot.entries.push_back(pilot);
  snapshot.entries.push_back(ranger);
  native_wing_replaced_objects={};
  auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==4,"both soldier bases and the pilot face/weapon visuals draw before replacement");
  native_wing_replaced_objects={pilot->object,0};
  native_wing_suppressed_count=0;
  native_wing_suppressed_attachments=0;
  plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==1 && plan.opaque[0].entry==ranger.get() &&
          native_wing_suppressed_count==1 && native_wing_suppressed_attachments==2,
          "Wing archive draw suppresses the pilot base and old face/weapon visuals, while keeping other players");
  native_wing_replaced_objects={};
  plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==4,"failed archive draw leaves the original soldier and attachments visible");
}
// Interpolated frames draw poses blended from the previous tick's, so an
// entry culled at its tick's bound but visible at the previous tick's is
// drawn (not a slot-4 call), with the LOD and key of its current bound;
// locked frames, alpha 1 and a bound motion of another tick cull as before.
void MovingVisibility() {
  const auto camera=MakeCamera();
  const auto& view=camera.visibility;
  const auto layout=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000})})});
  auto entry=Entry(1,{500,0,300},1,layout);
  entry->type=&kCharacter; entry->lod_thresholds={100,200};
  entry->models={{0x5000,layout},{0x5001,layout},{0x5002,layout}};
  entry->bound_motion={true,7,{0,0,50,1},{},1};
  const NativeFrameMotion interpolated{7,.5f,1,true,true},locked{7,.5f,1,false,false};
  Require(ClassifyNativeFullFrameModel(*entry,view).cull==C::Frustum,"the current bound is outside");
  const auto moving=ClassifyNativeFullFrameModelMoving(*entry,view,interpolated);
  Require(moving && moving.previous && moving.depth==300,"an entry visible at its previous bound is culled while interpolating");
  Require(ClassifyNativeFullFrameModelMoving(*entry,view,locked).cull==C::Frustum,"locked mode keeps the tick's bound");
  auto whole=interpolated; whole.fraction=1;
  Require(ClassifyNativeFullFrameModelMoving(*entry,view,whole).cull==C::Frustum,"alpha 1 draws the tick's bound");
  auto later=interpolated; later.tick=8;
  Require(ClassifyNativeFullFrameModelMoving(*entry,view,later).cull==C::Frustum,"a bound motion of an earlier tick is stationary");
  NativeRenderRegistrySnapshot snapshot;
  snapshot.entries.push_back(entry);
  const auto plan=PlanNativeFullFrameModels(snapshot,camera,{},false,interpolated);
  Require(plan.opaque.size()==1 && plan.opaque[0].model==2 && plan.opaque[0].depth==300 && plan.calls.empty() &&
    plan.stats.previous==1 && plan.stats.frustum==0,"the previous bound draws with the tick's LOD and is no slot-4 call");
  const auto still=PlanNativeFullFrameModels(snapshot,camera,{},false,locked);
  Require(still.opaque.empty() && still.stats.frustum==1 && !still.stats.previous,"locked mode planned a previous bound");
  // Visible at the tick: unchanged, whatever the previous bound.
  entry->centre={0,0,300,1}; entry->bound_motion.centre={500,0,300,1};
  const auto current=ClassifyNativeFullFrameModelMoving(*entry,view,interpolated);
  Require(current && !current.previous,"a visible entry is marked previous");
  // A hidden entry stays hidden.
  entry->centre={500,0,300,1}; entry->bound_motion.centre={0,0,50,1}; entry->hidden=true;
  Require(ClassifyNativeFullFrameModelMoving(*entry,view,interpolated).cull==C::Hidden,"a hidden entry was drawn at its previous bound");
  // Distance and box culls take the previous bound too.
  entry->hidden=false; entry->centre={0,0,600,1}; entry->cull_distance=500;
  Require(ClassifyNativeFullFrameModelMoving(*entry,view,interpolated).previous,"a distance cull ignored the previous bound");
}
void Lod() {
  const auto layout=Layout(0x1000,false,1,{Mesh(0,false,true,{})});
  NativeRenderEntry entry;
  for(int i=0;i<3;++i) entry.models.push_back({0x5000u+i,layout});
  entry.type=&kCharacter; entry.lod_thresholds={50,100};
  Require(SelectNativeFullFrameModelLod(entry,10)==0u,"character: no threshold passed selects the default");
  Require(SelectNativeFullFrameModelLod(entry,50)==0u,"character: thresholds compare strictly");
  Require(SelectNativeFullFrameModelLod(entry,60)==1u,"character: first threshold selects model 1");
  Require(SelectNativeFullFrameModelLod(entry,150)==2u,"character: second threshold selects model 2");
  entry.lod_thresholds={100,50};
  Require(SelectNativeFullFrameModelLod(entry,75)==2u,"character: the last passed threshold wins");
  entry.type=&kFieldParts; entry.lod_thresholds={1e9f,50,100};
  Require(SelectNativeFullFrameModelLod(entry,10)==0u,"field parts: below every threshold selects LOD 0");
  Require(SelectNativeFullFrameModelLod(entry,60)==1u,"field parts: LOD 1");
  Require(SelectNativeFullFrameModelLod(entry,150)==2u,"field parts: LOD 2");
  entry.lod_thresholds={0,50,100};
  Require(SelectNativeFullFrameModelLod(entry,10)==0u,"field parts: threshold 0 is never compared");
  entry.lod_thresholds={0,100,50};
  Require(SelectNativeFullFrameModelLod(entry,75)==2u,"field parts: the last passed threshold wins");
  entry.models[2].layout=nullptr;
  Require(!SelectNativeFullFrameModelLod(entry,75),"a LOD without a model draws nothing");
  entry.type=&kPlain;
  Require(SelectNativeFullFrameModelLod(entry,1e6f)==0u,"no LOD kind always selects the default");
}
void Constants() {
  const auto pose=Pose(3);
  {
    const auto layout=Layout(0x1000,false,3,{Mesh(2,false,true,{}),Mesh(0,false,true,{})});
    const auto values=NativeFullFrameModelConstantsFor(*layout,*pose,68);
    Require(!values.skinned && values.palette.empty() && values.bones==0,"rigid binds no palette");
    Require(values.worlds.size()==2 && values.worlds[0]==NativeModelWorldRegisters((*pose)[2]) &&
      values.worlds[1]==NativeModelWorldRegisters((*pose)[0]),"rigid binds each record's pose[rec+44]");
    const auto first=NativeRigidWorld((*pose)[2]);
    Require(std::bit_cast<float>(uint32_t(values.worlds[0][4])<<24|uint32_t(values.worlds[0][5])<<16|
      uint32_t(values.worlds[0][6])<<8|values.worlds[0][7])==first[1],"rigid world is the NativeRigidWorld transpose");
  }
  {
    // Skinned: record 0 is palette-skinned (rec+48 set), record 1 uploads bone 1.
    const auto layout=Layout(0x1000,true,3,{Mesh(0,true,false,{}),Mesh(1,false,true,{}),Mesh(0,true,false,{})});
    const auto values=NativeFullFrameModelConstantsFor(*layout,*pose,2);
    Require(values.skinned && values.bones==2 && values.palette.size()==24,"skinned palette is clamped to the runtime limit");
    std::vector<float> expected(24);
    PackNativeBonePalette(*pose,expected,2);
    Require(values.palette==expected,"skinned palette is PackNativeBonePalette");
    Require(values.worlds[0]==NativeModelWorldRegisters(kNativeSceneIdentity),"a skinned record before any upload sees identity");
    Require(values.worlds[1]==NativeModelWorldRegisters((*pose)[1]),"a rec+48==0 record uploads its bone");
    Require(values.worlds[2]==values.worlds[1],"a later skinned record sees the last uploaded bone");
    std::vector<NativeSceneMaterialInputs::Constant> constants{
      {false,"g_mWorldArray",std::vector<uint8_t>(68*48,0xcd),true},{false,"g_mWorld",std::vector<uint8_t>(64,0xab),true}};
    Require(BindNativeFullFrameModelPalette(constants,values.palette),"palette fits the shader array");
    Require(std::bit_cast<float>(uint32_t(constants[0].registers[0])<<24|uint32_t(constants[0].registers[1])<<16|
      uint32_t(constants[0].registers[2])<<8|constants[0].registers[3])==expected[0],"palette is stored big-endian");
    Require(constants[0].registers[96]==0 && constants[0].registers.back()==0,"the palette tail is zeroed");
    Require(constants[1].registers[0]==0xab,"g_mWorld is left to the capture");
    constants[0].registers.resize(32);
    Require(!BindNativeFullFrameModelPalette(constants,values.palette),"a palette larger than the shader array is refused");
  }
}
void SortKeys() {
  Require(NativeFullFrameModelKey(1,300,1,1,0)==300,"mode 1: fma(z,scale,offset)*bias");
  Require(NativeFullFrameModelKey(1,300,0.5f,2,10)==305,"mode 1 applies scale, offset and bias");
  Require(NativeFullFrameModelKey(1,-5,1,1,0)==0,"keys clamp at zero");
  Require(NativeFullFrameModelKey(1,70000,1,1,0)==65535,"keys clamp at 65535");
  Require(NativeFullFrameModelKey(2,12345,0.01f,1,0)==655,"mode 2: bias*65536, independent of depth");
  Require(NativeFullFrameModelKey(1,std::nanf(""),1,1,0)==0,"a NaN key converts to zero");
  const auto camera=MakeCamera();
  NativeRenderRegistrySnapshot snapshot;
  const auto transparent=[&](uint32_t object,float z,int32_t mode,float bias) {
    auto entry=Entry(object,{0,0,z}); entry->mode=mode; entry->sort_bias=bias; entry->cull_distance=1e6f;
    snapshot.entries.push_back(entry);
  };
  transparent(1,300,1,1);     // 300
  transparent(2,1000,1,1);    // 1000
  transparent(3,100,1,1);     // 100: high byte 0, never traversed
  transparent(4,70000,1,1);   // 65535
  transparent(5,20,2,0.01f);  // 655
  transparent(6,1000,1,1);    // 1000, after entry 2
  auto opaque=Entry(7,{0,0,50}); snapshot.entries.push_back(opaque);
  const auto plan=PlanNativeFullFrameModels(snapshot,camera);
  Require(plan.opaque.size()==1 && plan.opaque[0].entry->object==7,"mode 0 is opaque");
  Require(plan.stats.bucket_zero==1 && plan.transparent.size()==5,"bucket 0 keys are dropped");
  // Coverage census: the bucket-0 entry is parity (821A3BA0 skips it too); off, no marks.
  Require(plan.census.empty(),"no census marks unless asked");
  const auto counted=PlanNativeFullFrameModels(snapshot,camera,{},true);
  Require(counted.census.size()==1 && counted.census[0].status==NativeCoverageStatus::Parity &&
    std::string_view(counted.census[0].reason)=="bucket_zero","bucket 0 is a parity mark");
  const std::array<uint32_t,5> order{4,2,6,5,1};
  for(size_t i=0;i<order.size();++i) Require(plan.transparent[i].entry->object==order[i],"transparents draw key descending, ties in gather order");
  Require(plan.transparent[0].key==65535 && plan.transparent[3].key==655,"transparent keys are recorded");
}
void Instancing() {
  // Two model resources: A has two passes on one batch, B one pass. Entries
  // interleave A, B, A, A; the opaque order groups identical draws.
  const auto a=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000,0x3100})})});
  const auto b=Layout(0x1800,false,1,{Mesh(0,false,true,{Batch(0x2800,{0x3800})})});
  NativeRenderRegistrySnapshot snapshot;
  for(uint32_t i=0;i<4;++i) snapshot.entries.push_back(Entry(i+1,{0,0,100},1,i==1?b:a));
  const auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==4,"identical entries are all visible");
  const auto draws=OrderNativeFullFrameModelDraws(plan.opaque,true);
  Require(draws.size()==7,"every pass of every entry draws");
  // Pass 0 of A for items 0,2,3 adjacent, then B, then pass 1 of A for 0,2,3.
  const std::array<std::pair<uint32_t,uint32_t>,7> expected{{
    {0,0x3000},{2,0x3000},{3,0x3000},{1,0x3800},{0,0x3100},{2,0x3100},{3,0x3100}}};
  for(size_t i=0;i<expected.size();++i)
    Require(draws[i].item==expected[i].first && draws[i].draw.pass==expected[i].second,"identical draws are adjacent");
  for(uint32_t item=0;item<4;++item) {
    int last=-1;
    for(const auto& draw:draws) if(draw.item==item) { Require(int(draw.pass_index)>last,"an entry's passes keep their order"); last=int(draw.pass_index); }
  }
  // Transparent lists keep each entry's draws together in guest order.
  const auto sorted=OrderNativeFullFrameModelDraws(plan.opaque,false);
  Require(sorted[0].item==0 && sorted[1].item==0 && sorted[1].draw.pass==0x3100 && sorted[2].item==1,"transparent draws stay in item order");
  // A blending draw keeps its guest place: B's pass blends, so A's draws of
  // items 0 (before B) and 2, 3 (after it) are grouped only on their side.
  const auto blended=OrderNativeFullFrameModelDraws(plan.opaque,true,[](const NativeFullFrameModelDrawRef& ref) { return ref.draw.pass==0x3800; });
  const std::array<std::pair<uint32_t,uint32_t>,7> kept{{
    {0,0x3000},{0,0x3100},{1,0x3800},{2,0x3000},{3,0x3000},{2,0x3100},{3,0x3100}}};
  Require(blended.size()==kept.size(),"every draw is ordered");
  for(size_t i=0;i<kept.size();++i)
    Require(blended[i].item==kept[i].first && blended[i].draw.pass==kept[i].second,"no draw crosses a blending draw");
}
// NativeFullFrameModelOpaqueOrder: runs between blending draws are stably
// ordered by (pass index, batch, pass record); blending draws stay in place.
void OpaqueOrderAroundBlending() {
  using K=NativeFullFrameModelOrderKey;
  const std::vector<K> none{};
  Require(NativeFullFrameModelOpaqueOrder(none).empty(),"no draws, no order");
  // Guest order: two opaque draws, a blending one, three opaque, two blending
  // in a row, one opaque.
  const std::vector<K> keys{
    {1,0x20,0x31,false},{0,0x20,0x30,false},{0,0x10,0x40,true},{1,0x10,0x31,false},{0,0x30,0x30,false},{0,0x10,0x30,false},
    {0,0x10,0x30,true},{0,0x00,0x00,true},{0,0x00,0x00,false}};
  const auto order=NativeFullFrameModelOpaqueOrder(keys);
  const std::vector<uint32_t> expected{1,0,2,5,4,3,6,7,8};
  Require(order==expected,"each opaque run sorts on its own; blending draws and the order around them are the guest's");
  // Without blending draws it is the stable sort over the whole list.
  std::vector<K> opaque=keys;
  for(auto& key:opaque) key.blends=false;
  std::vector<uint32_t> stable(opaque.size());
  for(uint32_t i=0;i<stable.size();++i) stable[i]=i;
  std::stable_sort(stable.begin(),stable.end(),[&](uint32_t a,uint32_t b) {
    return std::tie(opaque[a].pass_index,opaque[a].batch,opaque[a].pass)<std::tie(opaque[b].pass_index,opaque[b].batch,opaque[b].pass);
  });
  Require(NativeFullFrameModelOpaqueOrder(opaque)==stable,"all opaque: one stable sort");
  // All blending: the guest order.
  std::vector<K> blending=keys;
  for(auto& key:blending) key.blends=true;
  const auto kept=NativeFullFrameModelOpaqueOrder(blending);
  for(uint32_t i=0;i<kept.size();++i) Require(kept[i]==i,"all blending: guest order");
}
// 821C9DA8 sets: one item per world after the entry's own model, sharing its
// route; the sphere draws of every world are adjacent in the opaque order.
void InstancedWorlds() {
  auto sphere=std::make_shared<NativeModelLayout>();
  sphere->instance=0x9000; sphere->node=0x9100; sphere->single_world=true;
  sphere->meshes={Mesh(0,false,true,{Batch(0x9200,{0x9300})}),Mesh(0,true,false,{})};
  auto worlds=std::make_shared<std::vector<NativePoseMatrix>>(3);
  for(size_t w=0;w<3;++w) for(size_t i=0;i<16;++i) (*worlds)[w][i]=float(w*1000+i);
  auto mother=Entry(1,{0,0,100});
  mother->instanced.push_back({{sphere->instance,sphere},worlds});
  auto tree=Entry(2,{0,0,100});
  NativeRenderRegistrySnapshot snapshot;
  snapshot.entries.push_back(mother); snapshot.entries.push_back(tree);
  const auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==5 && plan.stats.instances==3 && plan.stats.opaque==5,"the model, three worlds, then the next entry");
  Require(plan.opaque[0].instanced==-1 && plan.opaque[1].instanced==0 && plan.opaque[1].world==0 && plan.opaque[3].world==2 &&
    plan.opaque[3].entry==mother.get() && plan.opaque[4].entry==tree.get(),"worlds follow their entry in record order");
  Require(&NativeFullFrameModelItemLayout(plan.opaque[2])==sphere.get() &&
    &NativeFullFrameModelItemLayout(plan.opaque[0])==mother->models[0].layout.get(),"an instance item names the sphere layout");
  const auto values=NativeFullFrameModelInstancedConstants(*sphere,(*worlds)[1]);
  Require(!values.skinned && values.palette.empty() && values.worlds.size()==2 &&
    values.worlds[0]==NativeModelWorldRegisters((*worlds)[1]) && values.worlds[1]==values.worlds[0],"every record uploads the one world");
  bool rejected=false;
  try { NativeFullFrameModelInstancedConstants(*mother->models[0].layout,(*worlds)[0]); } catch(const std::exception&) { rejected=true; }
  Require(rejected,"a pose layout is not drawn as instances");
  const auto draws=OrderNativeFullFrameModelDraws(plan.opaque,true);
  Require(draws.size()==5,"one draw per world and one per model");
  size_t first=draws.size();
  for(size_t i=0;i<draws.size();++i) if(draws[i].draw.pass==0x9300) { first=(std::min)(first,i); Require(i-first<3,"sphere draws are adjacent"); }
  Require(first<draws.size(),"the sphere draws");
  // Without a pose the model is dropped, not its instances; an undecoded set draws nothing.
  mother->pose=Pose(4);
  auto undecoded=Entry(3,{0,0,100}); undecoded->instanced.push_back({{0x9400,nullptr},worlds});
  NativeRenderRegistrySnapshot unposed;
  unposed.entries.push_back(mother); unposed.entries.push_back(undecoded);
  const auto partial=PlanNativeFullFrameModels(unposed,MakeCamera());
  Require(partial.stats.no_pose==1 && partial.stats.no_instanced==1 && partial.opaque.size()==4 &&
    partial.opaque[0].instanced==0 && partial.opaque[3].entry==undecoded.get() && partial.opaque[3].instanced==-1,
    "instances survive a missing pose");
}
// 820DEA08: 8210AE48's LOD model, then the face (820DB268), then each weapon
// (820DE790 -> 820E1A80), all inside the one slot-4 call: attachment items
// follow their entry's model in published order, share its route and key,
// and draw with their own layout and pose; an attachment whose model has not
// decoded for its pose is skipped alone.
void AttachmentsFollowTheModel() {
  const auto face=Layout(0x4000,false,1,{Mesh(0,false,true,{Batch(0x4100,{0x4200})})});
  const auto weapon=Layout(0x5000,true,2,{Mesh(0,true,false,{Batch(0x5100,{0x5200})})});
  const auto soldier=[&](uint32_t object,float z,int32_t mode) {
    auto entry=Entry(object,{0,0,z}); entry->mode=mode; entry->sort_bias=1; entry->cull_distance=1e6f;
    entry->attachments.push_back({{0x1588,face},0x1636,Pose(1)});
    entry->attachments.push_back({{0x1100,nullptr},0x1144,Pose(2)});   // Not decoded yet.
    entry->attachments.push_back({{0x2100,weapon},0x2144,Pose(2)});
    entry->attachments.push_back({{0x3100,weapon},0x3144,Pose(3)});    // Pose not the layout's size.
    return entry;
  };
  NativeRenderRegistrySnapshot snapshot;
  const auto opaque=soldier(1,100,0);
  const auto filed=soldier(2,1000,1);
  const auto unposed=soldier(3,100,0); unposed->pose.reset();
  const auto after=Entry(4,{0,0,100});
  for(const auto& entry:{opaque,filed,unposed,after}) snapshot.entries.push_back(entry);
  const auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.stats.attachments==6 && plan.stats.no_attachment==6 && plan.stats.no_pose==1,"attachments counted");
  {
    // Coverage census: one uncovered mark per attachment left undrawn and per unposed model.
    const auto counted=PlanNativeFullFrameModels(snapshot,MakeCamera(),{},true);
    size_t attachments=0,poses=0;
    for(const auto& mark:counted.census) {
      Require(mark.status==NativeCoverageStatus::Uncovered,"plan skips are uncovered");
      attachments+=std::string_view(mark.reason)=="models_no_attachment";
      poses+=std::string_view(mark.reason)=="models_no_pose";
    }
    Require(counted.census.size()==7 && attachments==6 && poses==1,"census marks for the plan's skips");
  }
  Require(plan.opaque.size()==6,"model, face and weapon; face and weapon without the model; the next entry");
  Require(plan.opaque[0].entry==opaque.get() && plan.opaque[0].attachment==-1 &&
    plan.opaque[1].entry==opaque.get() && plan.opaque[1].attachment==0 &&
    plan.opaque[2].entry==opaque.get() && plan.opaque[2].attachment==2 &&
    plan.opaque[3].entry==unposed.get() && plan.opaque[3].attachment==0 && plan.opaque[4].attachment==2 &&
    plan.opaque[5].entry==after.get() && plan.opaque[5].attachment==-1,"attachments follow their model in guest order");
  Require(&NativeFullFrameModelItemLayout(plan.opaque[1])==face.get() && &NativeFullFrameModelItemLayout(plan.opaque[2])==weapon.get() &&
    NativeFullFrameModelItemLayoutObject(plan.opaque[2])==weapon,"an attachment item draws its own layout");
  Require(NativeFullFrameModelItemPose(plan.opaque[2]).first==&opaque->attachments[2].pose &&
    NativeFullFrameModelItemPose(plan.opaque[2]).second==&opaque->attachments[2].motion &&
    NativeFullFrameModelItemPose(plan.opaque[0]).first==&opaque->pose,"an attachment item draws its own pose");
  Require(plan.transparent.size()==3 && plan.transparent[0].attachment==-1 && plan.transparent[1].attachment==0 &&
    plan.transparent[2].attachment==2 && plan.transparent[1].key==plan.transparent[0].key && plan.transparent[2].key==1000,
    "a filed entry's attachments share its key and stay in order");
  const auto draws=OrderNativeFullFrameModelDraws(plan.transparent,false);
  Require(draws.size()==3 && draws[0].item==0 && draws[1].item==1 && draws[2].item==2 && draws[2].draw.pass==0x5200,
    "transparent attachment draws follow the model's");
}
// A valid bone: rows scaled (sx, sy, sz) of a rotation about z, and a translation.
NativePoseMatrix Bone(float angle,std::array<float,3> scale,std::array<float,3> at) {
  const float c=std::cos(angle),s=std::sin(angle);
  return {c*scale[0],s*scale[0],0,0, -s*scale[1],c*scale[1],0,0, 0,0,scale[2],0, at[0],at[1],at[2],1};
}
// The pose source: the published pose unless the frame interpolates a pose of
// its tick with a previous one; blended bones are BlendNativePosePrepared's.
void PoseSource() {
  auto previous=std::make_shared<std::vector<NativePoseMatrix>>();
  auto current=std::make_shared<std::vector<NativePoseMatrix>>();
  previous->push_back(Bone(.1f,{1,2,1},{0,0,0}));     current->push_back(Bone(.5f,{2,2,1},{10,4,-2}));  // Moving.
  previous->push_back(Bone(1,{1,1,1},{5,5,5}));       current->push_back((*previous)[1]);               // Stationary.
  previous->push_back(Bone(.2f,{1,1,1},{0,0,0}));     current->push_back(Bone(.3f,{1,1,1},{1,0,0}));
  (*current)[2][1]+=.5f;                                                                             // Sheared.
  previous->push_back(Bone(.2f,{1,1,1},{0,0,0}));     current->push_back(Bone(.3f,{1,1,1},{900,0,0}));  // Cut.
  const NativeRenderPose pose=current;
  const NativeRenderPoseMotion motion{previous,7,false};
  const NativeFrameMotion frame{7,.5f,1,true};
  NativeRenderPoseBlender blender;
  // Off: the published pose itself.
  auto off=frame; off.interpolate=false;
  Require(blender.Pose(pose,motion,off).data()==current->data(),"interpolation off draws the published pose");
  auto other=frame; other.tick=8;
  Require(blender.Pose(pose,motion,other).data()==current->data(),"a pose of an earlier tick is stationary since");
  auto end=frame; end.fraction=1;
  Require(blender.Pose(pose,motion,end).data()==current->data(),"alpha 1 draws the published pose");
  Require(blender.Pose(pose,{previous,7,true},frame).data()==current->data(),"a render-dependent pose is not blended again");
  Require(blender.Pose(pose,{nullptr,7,false},frame).data()==current->data(),"no previous pose, no blend");
  Require(blender.stats().blended==0,"nothing blended yet");
  const auto same=[](const NativePoseMatrix& a,const NativePoseMatrix& b) { return !std::memcmp(a.data(),b.data(),sizeof(a)); };
  auto start=frame; start.fraction=0;
  const auto first=blender.Pose(pose,motion,start);
  const std::vector<NativePoseMatrix> at_start(first.begin(),first.end());
  Require(same(at_start[0],(*previous)[0]),"alpha 0 draws the previous pose's bits");
  Require(same(at_start[1],(*current)[1]) && same(at_start[2],(*current)[2]) && same(at_start[3],(*current)[3]),
    "alpha 0: stationary, sheared and cut bones keep the current bits");
  const auto second=blender.Pose(pose,motion,frame);
  const std::vector<NativePoseMatrix> half(second.begin(),second.end());
  Require(same(half[0],BlendNativePoseMatrix((*previous)[0],(*current)[0],.5f)) && !same(half[0],(*current)[0]),
    "a moving bone is BlendNativePoseMatrix's");
  Require(same(half[1],(*current)[1]),"a stationary bone keeps the current bits");
  Require(same(half[2],(*current)[2]),"a sheared bone passes through");
  Require(same(half[3],(*current)[3]),"a cut bone is not swept");
  Require(blender.stats().blended==2 && blender.stats().prepared==1 && blender.stats().reused==1,"the pair is prepared once and reused");
  // One matrix of a pose (an instanced world), and a pose of another size.
  Require(same(blender.Matrix(pose,motion,0,frame),half[0]) && same(blender.Matrix(pose,motion,0,off),(*current)[0]),
    "an instanced world blends as a bone");
  auto shorter=std::make_shared<std::vector<NativePoseMatrix>>(previous->begin(),previous->begin()+2);
  Require(blender.Pose(pose,{shorter,7,false},frame).data()==current->data(),"a previous pose of another size is not blended");
  // Rows unused for two frames are released.
  blender.EndFrame();
  Require(blender.size()==1,"a row used this frame is kept");
  blender.EndFrame();
  Require(blender.size()==0,"a row unused since the last frame is dropped");
}
void BaseState() {
  NativeFullFrameModelTargets targets; targets.dsv_format=1;
  const auto state=NativeFullFrameModelBaseState(targets);
  Require(state.render.depth_requested==1 && (state.render.words[1]&2),"base state enables depth test");
  Require(state.render.blend_control==0 || !(state.render.blend_control&0x80000000u),"base state disables blending");
  targets.count=5;
  bool rejected=false;
  try { NativeFullFrameModelBaseState(targets); } catch(const std::exception&) { rejected=true; }
  Require(rejected,"more than four color targets are refused");
  // One base state for every full-frame scene pass.
  Require(&kNativeFullFrameModelBaseOperations==&kNativeFullFrameBaseOperations,"models share the full-frame base operations");
  targets.count=1;
  Require(NativeFullFrameModelBaseState(targets)==NativeFullFrameBaseState(targets),"models share the full-frame base state");
}
using SourcePair=std::pair<std::shared_ptr<const int>,std::shared_ptr<const int>>;
void SourceTable() {
  NativeFullFrameModelSourceTable<SourcePair> table;
  const auto layout=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000})})});
  auto program=std::make_shared<const int>(1),geometry=std::make_shared<const int>(2);
  int fetched=0;
  const auto fetch=[&] { ++fetched; return SourcePair{program,geometry}; };
  const auto keep=[](const SourcePair& value) { return value.first && value.second; };
  const auto first=table.Get(0x3000,0x2000,layout,1,fetch,keep);
  Require(fetched==1 && first.first==program && first.second==geometry,"the first frame fetches the sources");
  table.EndFrame();
  const auto second=table.Get(0x3000,0x2000,layout,1,fetch,keep);
  Require(fetched==1 && second==first && table.hits==1,"the second frame reuses them without the providers");
  // The providers' generation moves with a rebuilt program or reloaded geometry.
  program=std::make_shared<const int>(3);
  const auto rebuilt=table.Get(0x3000,0x2000,layout,2,fetch,keep);
  Require(fetched==2 && rebuilt.first==program,"a new generation fetches the rebuilt program");
  geometry=std::make_shared<const int>(4);
  const auto reloaded=table.Get(0x3000,0x2000,layout,3,fetch,keep);
  Require(fetched==3 && reloaded.second==geometry,"a new generation fetches the reloaded geometry");
  Require(table.Get(0x3000,0x2000,layout,3,fetch,keep)==reloaded && fetched==3,"the refetched row is reused at its generation");
  // A new layout generation is a new layout object: its own row.
  const auto relayout=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000})})});
  table.Get(0x3000,0x2000,relayout,3,fetch,keep);
  Require(fetched==4 && table.size()==2,"a new layout fetches its own sources");
  // A missing source is asked again; an unversioned source is never kept.
  geometry=nullptr;
  table.Get(0x3100,0x2000,layout,3,fetch,keep); table.Get(0x3100,0x2000,layout,3,fetch,keep);
  Require(fetched==6,"a missing geometry is not stored");
  geometry=std::make_shared<const int>(5);
  table.Get(0x3000,0x2000,layout,kNativeFullFrameModelUnversioned,fetch,keep);
  table.Get(0x3000,0x2000,layout,kNativeFullFrameModelUnversioned,fetch,keep);
  Require(fetched==8,"without a generation every use fetches");
}
// The host's change signal (NativeFullFrameModelSourceMemo): it advances only
// when a provider, asked again for every result a current row holds, returns
// another object (or none, or throws) or a host identity moved; rows
// refetched after an advance are served from the results just asked for.
void SourceMemo() {
  using Program=std::shared_ptr<const int>;
  using Memo=NativeFullFrameModelSourceMemo<int,Program,uint32_t,uint32_t,Program>;
  Memo memo(2,64,0);
  int host=1;
  std::map<uint32_t,Program> programs{{0x3000,std::make_shared<const int>(1)},{0x3100,std::make_shared<const int>(2)},
    {0x3200,std::make_shared<const int>(3)}};
  std::map<uint32_t,Program> geometry{{0x2000,std::make_shared<const int>(10)},{0x2100,std::make_shared<const int>(11)}};
  bool throws=false;
  size_t asked=0,runs=0,fetched=0;
  const auto validate=[&] {
    return memo.Validate([&] { return host; },
      [&](uint32_t pass) { ++asked; if(throws) throw std::runtime_error("provider"); return programs.at(pass); },
      [&](uint32_t batch) { ++asked; return geometry.at(batch); },
      [&](const auto& work) { ++runs; work(); });
  };
  const auto program=[&](uint32_t pass) { return memo.ProgramFor(pass,[&] { ++fetched; return programs.at(pass); }); };
  const auto batch=[&](uint32_t address) { return memo.GeometryFor(address,address,[&] { ++fetched; return geometry.at(address); }); };
  const auto first=validate();
  Require(first==1 && asked==0 && runs==1,"the first Build advances on its host");
  Require(program(0x3000)==programs[0x3000] && program(0x3100)==programs[0x3100] && program(0x3000)==programs[0x3000] &&
    batch(0x2000)==geometry[0x2000] && batch(0x2100)==geometry[0x2100] && fetched==4 && memo.size()==4,
    "each distinct program and geometry is fetched once");
  // Unchanged: every remembered result asked again, in chunks of two, one
  // slice each; the generation holds and nothing is fetched.
  asked=0; runs=0;
  Require(validate()==first && asked==4 && runs==2 && memo.stats().validated==4,"an unchanged Build moved the generation");
  // A refreshed program (a constant value moved on any iteration): the
  // generation advances, and refetched rows are served from what was just
  // asked, the new program included, without a provider call.
  programs[0x3100]=std::make_shared<const int>(20);
  const auto second=validate();
  Require(second==first+1 && memo.stats().changes==1,"a refreshed program did not advance the generation");
  fetched=0;
  Require(program(0x3100)==programs[0x3100] && program(0x3000)==programs[0x3000] && batch(0x2000)==geometry[0x2000] && fetched==0,
    "rows refetched after an advance called a provider");
  // What no row asked for since the advance (0x2100) is dropped.
  asked=0;
  Require(validate()==second && asked==3,"a result no current row holds was still validated");
  Require(batch(0x2100)==geometry[0x2100] && fetched==1,"a dropped result is fetched again");
  // Reloaded geometry advances too.
  geometry[0x2000]=std::make_shared<const int>(12);
  const auto third=validate();
  Require(third==second+1 && batch(0x2000)==geometry[0x2000] && fetched==1,"reloaded geometry");
  // A result that is now missing: advance, not carried, asked again.
  Require(program(0x3000)==programs[0x3000] && program(0x3100)==programs[0x3100] && fetched==1,"carried programs");
  auto missing=programs[0x3000]; programs[0x3000]=nullptr;
  const auto fourth=validate();
  Require(fourth==third+1 && !program(0x3000) && fetched==2,"a missing program was carried or not asked again");
  programs[0x3000]=missing;
  Require(program(0x3000)==missing && fetched==3,"a missing program is not remembered");
  program(0x3100); batch(0x2000);
  // A provider that throws advances.
  throws=true;
  const auto fifth=validate();
  throws=false;
  Require(fifth==fourth+1,"a throwing provider did not advance");
  // A host change advances without asking the providers and carries nothing.
  program(0x3000); fetched=0; asked=0;
  host=2;
  Require(validate()==fifth+1 && asked==0 && memo.stats().host_changes==2,"a host change");
  Require(program(0x3000)==programs[0x3000] && fetched==1,"a host change carried a result");
  // The side table over the memo's generation: rows hit while it holds.
  NativeFullFrameModelSourceTable<SourcePair> table;
  const auto layout=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000})})});
  size_t rows=0;
  const auto row=[&](uint64_t generation) {
    return table.Get(0x3000,0x2000,layout,generation,[&] { ++rows; return SourcePair{program(0x3000),batch(0x2000)}; },
      [](const SourcePair& value) { return value.first && value.second; });
  };
  auto generation=validate(); row(generation);
  for(int frame=0;frame<3;++frame) { generation=validate(); row(generation); }
  Require(rows==1 && table.hits==3,"rows are fetched once while nothing changes");
  programs[0x3000]=std::make_shared<const int>(30);
  generation=validate(); row(generation);
  Require(rows==2 && row(generation).first==programs[0x3000],"a changed program refetches its rows");
  // Pruning: while some result is stale (no row asked for it in the last
  // `recent` Validates), after `age` idle Builds the generation advances
  // without a provider call; past max(`limit`, twice the live results) as well.
  Memo aging(16,64,3,1);
  const auto age=[&] { return aging.Validate([&] { return host; },[&](uint32_t pass) { return programs.at(pass); },
    [&](uint32_t address) { return geometry.at(address); },[](const auto& work) { work(); }); };
  const auto start=age();
  aging.ProgramFor(0x3000,[&] { return programs.at(0x3000); });
  Require(age()==start && age()==start && age()==start+1 && aging.stats().prunes==1,"an idle memo is pruned after its age");
  fetched=0;
  Require(aging.ProgramFor(0x3000,[&] { ++fetched; return programs.at(0x3000); })==programs[0x3000] && fetched==0,
    "a prune carries what it asked");
  // A live working set over `limit` is kept at its generation (not shed and
  // re-sourced at every Validate); once part of it goes stale and the rest is
  // under half of what is remembered, it is pruned.
  Memo bounded(16,1,0,1);
  const auto bound=[&] { return bounded.Validate([&] { return host; },[&](uint32_t pass) { return programs.at(pass); },
    [&](uint32_t address) { return geometry.at(address); },[](const auto& work) { work(); }); };
  const auto held=bound();
  for(int frame=0;frame<8;++frame) {
    for(const auto pass:{0x3000u,0x3100u,0x3200u}) bounded.ProgramFor(pass,[&] { return programs.at(pass); });
    Require(bound()==held,"a live working set over the limit was pruned");
  }
  Require(bounded.stats().prunes==0 && bounded.size()==3,"a live working set was shed");
  bounded.ProgramFor(0x3000,[&] { return programs.at(0x3000); }); bounded.ProgramFor(0x3100,[&] { return programs.at(0x3100); });
  Require(bound()==held,"one stale result of three is within twice the live set");
  Require(bound()==held+1 && bounded.stats().prunes==1,"a memo whose results went stale past its limit is not pruned");
  // An equivalent result (same() accepts it) is not a change: the remembered
  // object keeps serving, and a non-equivalent one still advances.
  Memo equivalent(16,64,0);
  const auto equal_values=[&] {
    return equivalent.Validate([&] { return host; },[&](uint32_t pass) { return programs.at(pass); },
      [&](uint32_t address) { return geometry.at(address); },[](const auto& work) { work(); },
      [](const Program& held,const Program& now) { return *held==*now; });
  };
  const auto kept=equal_values();
  const auto remembered=equivalent.ProgramFor(0x3000,[&] { return programs.at(0x3000); });
  programs[0x3000]=std::make_shared<const int>(*remembered);
  Require(equal_values()==kept && equivalent.stats().equivalents==1 && equivalent.ProgramFor(0x3000,[&] { return nullptr; })==remembered,
    "an equivalent program advanced or replaced the remembered one");
  programs[0x3000]=std::make_shared<const int>(*remembered+1);
  Require(equal_values()==kept+1 && equivalent.ProgramFor(0x3000,[&] { return nullptr; })==programs[0x3000],
    "a program with another value did not advance");
  // NativeFullFrameModelSameProgram: only pass-owned globals' values may differ.
  {
    auto program=std::make_shared<NativeSceneMaterialProgram>();
    NativeSceneGroupMaterial a;
    a.group=0x3000; a.program=program;
    a.constants={{false,"g_mViewProjection",std::vector<uint8_t>(64,1),true},{false,"g_mView",std::vector<uint8_t>(64,1),true},
      {false,"m_WaterTime",std::vector<uint8_t>(16,1),true},{false,"g_Time",std::vector<uint8_t>(16,1),true},
      {false,"g_mViewProjection",std::vector<uint8_t>(64,1),false},{true,"tint",std::vector<uint8_t>(16,1),false}};
    const auto with=[&](size_t index,auto&& change) { auto b=a; change(b.constants[index]); return NativeFullFrameModelSameProgram(a,b); };
    Require(NativeFullFrameModelSameProgram(a,a),"a program is its own equivalent");
    Require(with(0,[](auto& c) { c.registers[5]^=1; }) && with(1,[](auto& c) { c.registers[63]^=1; }) &&
      with(2,[](auto& c) { c.registers[0]^=1; }),"a moved camera or animation global is equivalent");
    Require(!with(3,[](auto& c) { c.registers[0]^=1; }) && !with(4,[](auto& c) { c.registers[0]^=1; }) &&
      !with(5,[](auto& c) { c.registers[0]^=1; }),"another constant's value (a local of a pass-owned name too) is not");
    Require(!with(0,[](auto& c) { c.registers.resize(48); }) && !with(1,[](auto& c) { c.pixel=true; }),
      "a pass-owned global's extent or stage is not a value");
    auto rebuilt=a; rebuilt.program=std::make_shared<NativeSceneMaterialProgram>();
    auto regrouped=a; regrouped.group=0x3100;
    Require(!NativeFullFrameModelSameProgram(a,rebuilt) && !NativeFullFrameModelSameProgram(a,regrouped),"another program or group");
  }
  // Nothing stale: an idle memo is never pruned for its age.
  Memo idle(16,64,2,4);
  const auto idle_validate=[&] { return idle.Validate([&] { return host; },[&](uint32_t pass) { return programs.at(pass); },
    [&](uint32_t address) { return geometry.at(address); },[](const auto& work) { work(); }); };
  const auto idle_start=idle_validate();
  for(int frame=0;frame<8;++frame) {
    idle.ProgramFor(0x3000,[&] { return programs.at(0x3000); });
    Require(idle_validate()==idle_start,"a memo with nothing stale was pruned for its age");
  }
}
NativeFullFrameModelMaterialKey MaterialKey(uint32_t pass,std::shared_ptr<const void> program,std::shared_ptr<const void> geometry) {
  NativeFullFrameModelTargets targets; targets.dsv_format=1;
  return {pass,false,std::move(program),std::move(geometry),NativeFullFrameModelBaseState(targets),targets,-1};
}
void MaterialCache() {
  using Cache=NativeFullFrameModelMaterialCache<int>;
  Cache cache;
  const auto key=MaterialKey(0x3000,std::make_shared<const int>(1),std::make_shared<const int>(2));
  const std::vector<NativeSceneMaterialInputs::Constant> constants{{false,"g_vColor",std::vector<uint8_t>(16,1),false}};
  Require(!cache.Candidate(key),"the first frame misses");
  cache.Store(key,constants,7,nullptr,{});
  cache.EndFrame();
  NativeSceneView camera;
  auto* entry=cache.Candidate(key);
  Require(entry && entry->material==7 && Cache::Current(*entry,constants,nullptr,camera),"the second frame hits the stored resolve");
  auto moved=constants; moved[0].registers[0]=2;
  Require(!Cache::Current(*entry,moved,nullptr,camera),"a moved constant is not current");
  auto program=key; program.program=std::make_shared<const int>(1);
  Require(!cache.Candidate(program),"a rebuilt program misses");
  auto geometry=key; geometry.geometry=std::make_shared<const int>(2);
  Require(!cache.Candidate(geometry),"reloaded geometry misses");
  auto filtering=key; filtering.filtering=4;
  Require(!cache.Candidate(filtering),"a filtering change misses");
  auto targets=key; targets.targets.reverse_depth=true;
  Require(!cache.Candidate(targets),"a target change misses");
  auto skinned=key; skinned.skinned=true;
  Require(!cache.Candidate(skinned),"skinned and rigid rows are distinct");
  // The rebuilt program's resolve is its own row; the old one ages out.
  cache.Store(program,constants,8,nullptr,{});
  Require(cache.Candidate(program)->material==8 && cache.Candidate(key)->material==7 && cache.size()==2,
    "each program generation keeps its own resolve");
  for(int frame=0;frame<600;++frame) { cache.Candidate(program); cache.EndFrame(); }
  Require(!cache.Candidate(key) && cache.Candidate(program) && cache.size()==1,"unused rows age out");
}
void RigidInstancing() {
  // Three identical rigid entries with their own poses: every draw finds the
  // one material row, the draws are adjacent and each keeps its own world.
  const auto layout=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000})})});
  NativeRenderRegistrySnapshot snapshot;
  for(uint32_t i=0;i<3;++i) {
    auto entry=Entry(i+1,{float(i),0,100},1,layout);
    auto pose=std::make_shared<std::vector<NativePoseMatrix>>(1,NativePoseMatrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1});
    (*pose)[0][12]=float(i*10);
    entry->pose=pose;
    snapshot.entries.push_back(entry);
  }
  const auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==3,"identical rigid entries are visible");
  const auto draws=OrderNativeFullFrameModelDraws(plan.opaque,true);
  Require(draws.size()==3 && draws[0].item==0 && draws[1].item==1 && draws[2].item==2,"identical draws are adjacent");
  NativeFullFrameModelMaterialCache<int> cache;
  const auto program=std::make_shared<const int>(1),geometry=std::make_shared<const int>(2);
  int stored=0;
  std::vector<int> materials;
  std::vector<std::array<uint8_t,64>> worlds;
  for(int frame=0;frame<2;++frame) {
    for(const auto& ref:draws) {
      const auto& item=plan.opaque[ref.item];
      const auto& model=*item.entry->models[item.model].layout;
      const auto key=MaterialKey(ref.draw.pass,program,geometry);
      auto* entry=cache.Candidate(key);
      if(!entry) entry=&cache.Store(key,{},stored++,nullptr,{});
      materials.push_back(entry->material);
      worlds.push_back(NativeFullFrameModelConstantsFor(model,*item.entry->pose,68).worlds[ref.draw.mesh]);
    }
    cache.EndFrame();
  }
  Require(stored==1 && cache.size()==1 && std::count(materials.begin(),materials.end(),0)==6,
    "identical rigid entries share one material across frames");
  Require(worlds[0]!=worlds[1] && worlds[1]!=worlds[2] && worlds[0]==worlds[3],"each instance keeps its own world");
}
void InstancedCache() {
  // The mothership's single-world sphere items: every world's draw uses one
  // source row (the set's layout object) and one material row across frames,
  // with its own world, so the renderer instances them.
  auto sphere=std::make_shared<NativeModelLayout>();
  sphere->instance=0x9000; sphere->node=0x9100; sphere->single_world=true;
  sphere->meshes={Mesh(0,false,true,{Batch(0x9200,{0x9300})})};
  auto worlds=std::make_shared<std::vector<NativePoseMatrix>>(4,NativePoseMatrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1});
  for(size_t w=0;w<worlds->size();++w) (*worlds)[w][12]=float(w*10);
  auto mother=Entry(1,{0,0,100});
  mother->instanced.push_back({{sphere->instance,sphere},worlds});
  NativeRenderRegistrySnapshot snapshot;
  snapshot.entries.push_back(mother);
  const auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==5 && plan.stats.instances==4,"the model and four sphere worlds");
  NativeFullFrameModelSourceTable<SourcePair> table;
  NativeFullFrameModelMaterialCache<int> cache;
  const auto program=std::make_shared<const int>(1),geometry=std::make_shared<const int>(2);
  int fetched=0,stored=0;
  const auto fetch=[&] { ++fetched; return SourcePair{program,geometry}; };
  const auto keep=[](const SourcePair& value) { return value.first && value.second; };
  std::vector<std::array<uint8_t,64>> sphere_worlds;
  for(int frame=0;frame<2;++frame) {
    for(const auto& ref:OrderNativeFullFrameModelDraws(plan.opaque,true)) {
      const auto& item=plan.opaque[ref.item];
      if(item.instanced<0) continue;
      const auto& set=item.entry->instanced[size_t(item.instanced)];
      const auto& layout=NativeFullFrameModelItemLayout(item);
      Require(&layout==sphere.get(),"an instance item draws the set's layout");
      const auto source=table.Get(ref.draw.pass,layout.meshes[ref.draw.mesh].batches[ref.draw.batch].address,set.model.layout,1,fetch,keep);
      const auto key=MaterialKey(ref.draw.pass,source.first,source.second);
      if(!cache.Candidate(key)) cache.Store(key,{},stored++,nullptr,{});
      if(!frame) sphere_worlds.push_back(NativeFullFrameModelInstancedConstants(layout,set.worlds->at(item.world)).worlds[ref.draw.mesh]);
    }
    table.EndFrame(); cache.EndFrame();
  }
  Require(fetched==1 && table.size()==1,"every sphere world shares one source row across frames");
  Require(stored==1 && cache.size()==1,"every sphere world shares one material row across frames");
  Require(sphere_worlds.size()==4 && sphere_worlds[0]!=sphere_worlds[1] && sphere_worlds[2]!=sphere_worlds[3],
    "each sphere instance keeps its own world");
}
// The +712 = +708 set: every clBrokenObject 821C0C00 would hand to slot 4
// (visible, mode 0 or a traversed bucket), drawn or not; nothing else.
void BrokenObjects() {
  const auto camera=MakeCamera();
  NativeRenderRegistrySnapshot snapshot;
  const auto add=[&](uint32_t object,std::array<float,3> centre,const NativeRenderClass* type=&kBroken) {
    auto entry=Entry(object,centre); entry->type=type; snapshot.entries.push_back(entry); return entry;
  };
  const auto drawn=add(1,{0,0,100});                                               // Posed and laid out: drawn.
  const auto unposed=add(2,{0,0,120}); unposed->pose.reset();                        // No native pose yet.
  const auto undecoded=add(3,{0,0,140}); undecoded->models[0].layout.reset();        // No layout yet.
  const auto modelless=add(4,{0,0,160}); modelless->models.clear(); modelless->pose.reset();
  const auto hidden=add(5,{0,0,100}); hidden->hidden=true;
  const auto outside=add(6,{500,0,100});
  const auto distant=add(7,{0,0,20000});
  const auto boxed=add(8,{105,0,100}); boxed->radius=10; boxed->axes={0.1f,0,0,0, 0,0.1f,0,0, 0,0,0.1f,0};
  const auto filed=add(9,{0,0,300}); filed->mode=1; filed->sort_bias=1;             // Key 300: traversed.
  const auto bucket_zero=add(10,{0,0,100}); bucket_zero->mode=1; bucket_zero->sort_bias=1; // Key 100: never traversed.
  const auto unsupported=add(11,{0,0,100}); unsupported->mode=3;
  const auto other=add(12,{0,0,100},&kPlain);                                        // Visible, not a clBrokenObject.
  const auto set=NativeFullFrameBrokenObjects(snapshot,camera);
  const std::vector<const NativeRenderEntry*> expected{drawn.get(),unposed.get(),undecoded.get(),modelless.get(),filed.get()};
  Require(set==expected,"every dispatched clBrokenObject is in the +712 set, drawn or not, in snapshot order");
  // The draw plan is the posed subset: the set is not.
  const auto plan=PlanNativeFullFrameModels(snapshot,camera);
  size_t drawn_broken=0;
  for(const auto* items:{&plan.opaque,&plan.transparent}) for(const auto& item:*items) drawn_broken+=item.entry->type==&kBroken;
  Require(drawn_broken==2 && plan.stats.no_model==2,"only the posed, laid-out objects are drawn");
  // Visibility decides: moving a hidden object back into view adds it.
  hidden->hidden=false; outside->centre={0,0,100,1};
  Require(NativeFullFrameBrokenObjects(snapshot,camera).size()==expected.size()+2,"visible again, stored again");
  Require(NativeFullFrameModelDispatched(ClassifyNativeFullFrameModel(*filed,camera.visibility),*filed,camera) &&
    !NativeFullFrameModelDispatched(ClassifyNativeFullFrameModel(*bucket_zero,camera.visibility),*bucket_zero,camera),
    "a filed object's slot 4 runs only from a traversed bucket");
}
// A skinned program: a column_major float4x3 palette (3 registers per bone, 4
// components) sharing $Globals with the world and camera matrices the capture
// zeroes, a float3 array (padded registers), a pixel local and a texture.
struct SkinnedFixture {
  using Constant=NativeSceneMaterialInputs::Constant;
  std::shared_ptr<NativeRenderBackend> backend;
  std::shared_ptr<NativeSceneMaterialProgram> program=std::make_shared<NativeSceneMaterialProgram>();
  std::shared_ptr<const NativeIndexedMesh::RetainedDraw> geometry;
  std::vector<Constant> constants;
  explicit SkinnedFixture(std::shared_ptr<NativeRenderBackend> with):backend(std::move(with)) {
    Effect effect;
    effect.source=R"(
      float4x3 g_mWorldArray[8];
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float3 g_vLights[4];
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; int bone=int(abs(position.z*7))%8;
        float3 skinned=mul(float4(position,1),g_mWorldArray[bone]);
        o.position=mul(mul(float4(skinned,1),g_mWorld),g_mViewProjection);
        o.color=float4(g_vLights[bone%4],1); return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )";
    program->backend=backend;
    program->vertex=program->reversed_vertex=CompileNativeShader(nullptr,effect,{false,"VS","vs_3_0"},"palette-test.fx");
    program->pixel=CompileNativeShader(nullptr,effect,{true,"PS","ps_3_0"},"palette-test.fx");
    std::vector<uint8_t> declaration(12),vertices(48),indices{0,0,0,1,0,2,0,0,0,2,0,3};
    Word(declaration,4,0x2a23b9);
    const float points[]{-.125f,-.25f,.5f, -.125f,.25f,.5f, .125f,.25f,.5f, .125f,-.25f,.5f};
    for(size_t i=0;i<12;++i) Word(vertices,i*4,std::bit_cast<uint32_t>(points[i]));
    NativeIndexedMesh mesh(*backend,program->vertex,declaration,12,vertices,indices,2);
    geometry=std::make_shared<const NativeIndexedMesh::RetainedDraw>(mesh.RetainDraw(backend,0,6));
    NativeBackendTextureDesc texture; texture.width=texture.height=1; texture.format=DXGI_FORMAT_R8G8B8A8_UNORM;
    const uint8_t white[]{255,255,255,255};
    program->inputs.textures.push_back({"image"}); program->inputs.textures.push_back({"imageSampler"});
    program->textures={backend->CreateTexture(texture,white),{}};
    // The published palette is whatever the last object left (never read).
    constants.push_back({false,"g_mWorldArray",std::vector<uint8_t>(32*16,0xcd),true});
    constants.push_back({false,"g_mWorld",Floats({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}),true});
    constants.push_back({false,"g_mViewProjection",Floats({2,0,0,0, 0,2,0,0, 0,0,1,0, 0,0,0,1}),true});
    std::vector<uint8_t> lights(4*16);
    for(size_t i=0;i<16;++i) Word(lights,i*4,std::bit_cast<uint32_t>(float(i)+.5f));
    constants.push_back({false,"g_vLights",lights,true});
    constants.push_back({true,"tint",Floats({1,.5f,.25f,1}),false});
  }
  static void Word(std::vector<uint8_t>& bytes,size_t offset,uint32_t word) {
    for(size_t i=0;i<4;++i) bytes[offset+i]=uint8_t(word>>(24-i*8));
  }
  static std::vector<uint8_t> Floats(std::initializer_list<float> values) {
    std::vector<uint8_t> bytes(values.size()*4);
    size_t i=0; for(const auto value:values) Word(bytes,4*i++,std::bit_cast<uint32_t>(value));
    return bytes;
  }
  NativeFullFrameModelPass Pass() const {
    NativeFullFrameModelPass pass;
    pass.targets.rtv_format[0]=DXGI_FORMAT_R8G8B8A8_UNORM; pass.targets.dsv_format=DXGI_FORMAT_D32_FLOAT;
    return pass;
  }
  // The per-draw capture the palette capture replaces: every constant bound by
  // name into fresh bindings with the palette bound, then CaptureNativeSceneMaterial.
  NativeSceneMaterialCapture Full(NativeBackendPipeline& pipeline,std::vector<Constant> bound,std::span<const float> palette,
      std::span<NativeBackendSampler* const> samplers,std::optional<std::array<float,4>> blend) const {
    Require(BindNativeFullFrameModelPalette(bound,palette),"the palette fits");
    return program->Capture(pipeline,false,bound,samplers,blend,true);
  }
};
bool SameCapture(const NativeSceneMaterialCapture& a,const NativeSceneMaterialCapture& b) {
  return a.material && b.material && a.material!=b.material && a.material->Equivalent(*b.material) &&
    a.material->fingerprint()==b.material->fingerprint() && !std::memcmp(a.world.data(),b.world.data(),sizeof(a.world)) &&
    NativeSceneCameraIdentical(a.camera,b.camera);
}
std::vector<float> Palette(uint32_t bones,float seed) {
  std::vector<float> palette(size_t(bones)*kNativeBonePaletteFloats);
  for(size_t i=0;i<palette.size();++i) palette[i]=seed+float(i)*.25f;
  return palette;
}
// NativeScenePaletteCapture::With is Capture of the same constants with the
// palette bound, byte for byte, in any order of palettes; it never shares.
void PaletteCapture(std::shared_ptr<NativeRenderBackend> backend) {
  SkinnedFixture fixture(backend);
  const auto& program=*fixture.program;
  NativeBackendPipelineDesc desc;
  desc.vertex_id=0x500; desc.pixel_id=0x501;
  desc.input_layout=fixture.geometry->input_layout().elements(); desc.input_layout_id=fixture.geometry->input_layout().fingerprint();
  desc.render_targets=1; desc.rtv_format=fixture.Pass().targets.rtv_format; desc.dsv_format=DXGI_FORMAT_D32_FLOAT;
  NativeMaterialRenderPass render; render.words={0x10001,0,0,0,15,0}; render.color_targets[0]=1;
  const auto resolved=program.Resolve(desc,false,fixture.constants,render,{},-1,true);
  auto& pipeline=*resolved.capture.material->pipeline();
  const auto blend=resolved.capture.material->blend_factor();
  NativeBackendSampler* sampler=resolved.capture.material->samplers().at(0).second;
  const std::array<NativeBackendSampler*,2> samplers{sampler,sampler};
  NativeScenePaletteCapture palette(program,pipeline,false,fixture.constants,samplers,blend);
  Require(palette.capture().material->Equivalent(*resolved.capture.material),"the row capture is Resolve's capture");
  std::vector<SkinnedFixture::Constant> replaced;
  for(const auto& constant:fixture.constants) if(constant.name=="g_mWorldArray") replaced.push_back(constant);
  NativeSceneMaterialCapture previous;
  for(const auto& [bones,seed]:{std::pair{3u,1.f},std::pair{8u,-7.f},std::pair{1u,40.f},std::pair{3u,1.f},std::pair{0u,0.f}}) {
    const auto values=Palette(bones,seed);
    Require(BindNativeFullFrameModelPalette(replaced[0],values),"the palette binds");
    const auto derived=palette.With(replaced);
    const auto full=fixture.Full(pipeline,fixture.constants,values,samplers,blend);
    Require(SameCapture(derived,full),"a derived palette material is the full capture's, byte for byte");
    Require(derived.material!=palette.capture().material,"every draw has its own material");
    if(previous.material && bones)
      Require(!previous.material->Equivalent(*derived.material),"the palette reaches the image");
    previous=derived;
  }
  // A padded (float3) array and the pixel local rebind the same way.
  auto lights=fixture.constants[3]; lights.registers[5]=0x42;
  auto tint=fixture.constants[4]; tint.registers[0]=0x3e;
  const std::vector<SkinnedFixture::Constant> all{replaced[0],lights,tint};
  auto bound=fixture.constants; bound[0]=replaced[0]; bound[3]=lights; bound[4]=tint;
  Require(SameCapture(palette.With(all),program.Capture(pipeline,false,bound,samplers,blend,true)),
    "any non-matrix constant is rebound as Capture binds it");
  // Recorded matrices are world or camera, not image bytes: refused.
  auto world=fixture.constants[1]; world.registers[0]^=0x40;
  bool refused=false;
  try { palette.With(std::span(&world,1)); } catch(const std::exception&) { refused=true; }
  Require(refused,"a captured matrix is not rebindable");
  auto shortened=replaced[0]; shortened.registers.resize(16);
  refused=false;
  try { palette.With(std::span(&shortened,1)); } catch(const std::exception&) { refused=true; }
  Require(refused,"a palette smaller than the shader array is refused as Capture refuses it");
}
// Build's skinned draws against full captures over frames: a miss resolves
// the row once, later frames reuse it with new palettes and a moved camera,
// and a moved published constant recaptures it; every draw's material, world
// and camera are the full capture's.
void SkinnedBuild(std::shared_ptr<NativeRenderBackend> backend) {
  SkinnedFixture fixture(backend);
  // Record 0 palette-skinned, record 1 uploads bone 1 (a g_mWorld of its own).
  const auto layout=Layout(0x1000,true,3,{Mesh(0,true,false,{Batch(0x2000,{0x3000})}),Mesh(1,false,true,{Batch(0x2100,{0x3000})})});
  NativeRenderRegistrySnapshot snapshot;
  std::vector<std::shared_ptr<NativeRenderEntry>> entries;
  for(uint32_t i=0;i<3;++i) { entries.push_back(Entry(i+1,{float(i),0,100},1,layout)); snapshot.entries.push_back(entries.back()); }
  auto camera=MakeCamera();
  const auto vp=[&](float scale) {
    for(size_t i=0;i<16;++i) camera.pass.view_projection[i]=std::bit_cast<uint32_t>(i%5?0.f:scale);
  };
  vp(1.5f);
  auto pass=fixture.Pass();
  // The pose each item should have drawn, and how many items blend.
  std::function<std::vector<NativePoseMatrix>(const NativeFullFrameModelItem&)> expected=[](const NativeFullFrameModelItem& item) {
    return *item.entry->pose;
  };
  uint64_t blended=0;
  uint64_t generation=1;
  auto published=std::make_shared<NativeSceneGroupMaterial>();
  published->program=fixture.program; published->constants=fixture.constants;
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t) { return std::shared_ptr<const NativeSceneGroupMaterial>(published); };
  sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { return fixture.geometry; };
  sources.generation=[&] { return generation; };
  NativeFullFrameModels models;
  const auto check=[&](const char* frame_name,uint64_t resolves,uint64_t captures,uint64_t hits) {
    const auto frame=models.Build(snapshot,camera,pass,sources);
    const auto& stats=frame.stats;
    Require(stats.drawn==3 && stats.draws==6 && stats.palettes==6 && stats.palette==0 && stats.failed==0,frame_name);
    Require(stats.resolves==resolves && stats.captures==captures && stats.cache_hits==hits && stats.blended==blended,frame_name);
    auto constants=published->constants;
    for(auto& constant:constants) camera.pass.Apply(constant);
    std::vector<std::pair<const NativeSceneInstance*,const NativeSceneView*>> drawn;
    for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances) drawn.emplace_back(object.get(),&batch.view);
    const auto refs=OrderNativeFullFrameModelDraws(frame.plan.opaque,true);
    Require(drawn.size()==refs.size(),"every draw is drawn in order");
    std::vector<const NativeSceneMaterial*> materials;
    for(size_t d=0;d<refs.size();++d) {
      const auto& item=frame.plan.opaque[refs[d].item];
      const auto values=NativeFullFrameModelConstantsFor(*layout,expected(item),pass.palette_limit);
      const auto& material=*drawn[d].first->object.material;
      NativeBackendSampler* sampler=material.samplers().at(0).second;
      const std::array<NativeBackendSampler*,2> samplers{sampler,sampler};
      auto full=fixture.Full(*material.pipeline(),constants,values.palette,samplers,material.blend_factor());
      if(NativeSceneCaptureBindsWorld(full)) ApplyNativeScenePublishedWorld(full,values.worlds[refs[d].draw.mesh]);
      NativeSceneMaterialCapture built{drawn[d].first->object.material,drawn[d].first->object.world,*drawn[d].second};
      Require(SameCapture(built,full),"a skinned draw's material, world and camera are the full capture's");
      materials.push_back(&material);
    }
    std::sort(materials.begin(),materials.end());
    Require(std::unique(materials.begin(),materials.end())==materials.end(),"skinned draws never share a material");
  };
  const auto pose=[&](float seed) {
    for(size_t e=0;e<entries.size();++e) {
      auto moved=std::make_shared<std::vector<NativePoseMatrix>>(3);
      for(size_t b=0;b<3;++b) for(size_t i=0;i<16;++i) (*moved)[b][i]=seed+float(e*100+b*16+i)*.125f;
      entries[e]->pose=moved;
    }
  };
  pose(1);
  check("the first frame resolves the row",1,0,0);
  pose(2);
  check("new palettes reuse the row",0,0,1);
  pose(3); vp(3.f);
  check("a moved camera is derived",0,0,1);
  auto republished=std::make_shared<NativeSceneGroupMaterial>(*published);
  republished->constants[3].registers[7]^=0x10;
  published=republished; ++generation;
  check("a moved published constant recaptures the row",0,1,0);
  // Pose motion: every entry moved from its previous tick's pose (one bone
  // stationary). Interpolation off draws the published poses; on, each drawn
  // pose is the stateless blend at the frame's fraction, and at fraction 0 the
  // previous pose.
  for(size_t e=0;e<entries.size();++e) {
    auto from=std::make_shared<std::vector<NativePoseMatrix>>(),to=std::make_shared<std::vector<NativePoseMatrix>>();
    for(size_t b=0;b<3;++b) {
      from->push_back(Bone(.1f*float(b),{1,1,1},{float(e),0,0}));
      to->push_back(Bone(.1f*float(b)+.3f,{1.5f,1,1},{float(e)+2,1,0}));
    }
    (*to)[1]=(*from)[1];
    entries[e]->pose=to; entries[e]->motion={from,9,false};
  }
  pass.motion={9,.25f,1,false};
  check("interpolation off draws the published poses",0,0,1);
  pass.motion.interpolate=true; blended=3;
  expected=[](const NativeFullFrameModelItem& item) {
    std::vector<NativePoseMatrix> pose;
    for(size_t b=0;b<item.entry->pose->size();++b)
      pose.push_back(BlendNativePoseMatrix((*item.entry->motion.previous)[b],(*item.entry->pose)[b],.25f));
    return pose;
  };
  check("interpolated poses are the stateless blend",0,0,1);
  pass.motion.fraction=0;
  expected=[](const NativeFullFrameModelItem& item) { return *item.entry->motion.previous; };
  check("alpha 0 draws the previous poses",0,0,1);
  pass.motion.fraction=1; blended=0;
  expected=[](const NativeFullFrameModelItem& item) { return *item.entry->pose; };
  check("alpha 1 draws the published poses",0,0,1);
  // The next tick's render with the same poses: stationary since, so every
  // object made at alpha 1 is carried.
  pass.motion={10,.5f,0,true};
  const auto carried=models.Build(snapshot,camera,pass,sources);
  Require(carried.stats.reused==6 && carried.stats.derived==0 && carried.stats.blended==0,
    "a pose of an earlier tick keeps carrying its objects");
  // Several views a frame age the caches once per frame: a blend prepared
  // in view 0 is reused next frame after three more views drew nothing, and
  // an item state outlives kStateAge Builds of views that do not draw it.
  for(size_t e=0;e<entries.size();++e) {
    auto from=std::make_shared<std::vector<NativePoseMatrix>>(),to=std::make_shared<std::vector<NativePoseMatrix>>();
    for(size_t b=0;b<3;++b) {
      from->push_back(Bone(.2f*float(b),{1,1,1},{float(e),0,0}));
      to->push_back(Bone(.2f*float(b)+.4f,{1,1.5f,1},{float(e)+3,1,0}));
    }
    entries[e]->pose=to; entries[e]->motion={from,11,false};
  }
  const NativeRenderRegistrySnapshot empty;
  const auto views=[&](const NativeRenderRegistrySnapshot& first,uint32_t count) {
    for(uint32_t v=0;v<count;++v) { pass.view=v; models.Build(v?empty:first,camera,pass,sources); }
    pass.view=0;
  };
  pass.motion={11,.5f,1,true};
  views(snapshot,4);
  const auto prepared=models.poses().stats().prepared;
  views(snapshot,4);
  Require(models.poses().stats().prepared==prepared,"a blend was prepared again after the views of one frame");
  const auto states=models.item_states();
  for(int frame=0;frame<40;++frame) views(empty,4);
  Require(models.item_states()==states,"item states aged by views, not frames");
  for(int frame=0;frame<140;++frame) views(empty,1);
  Require(models.item_states()==0,"item states unused for kStateAge frames were kept");
}
// Attachments through Build: the face draws after the model with its own
// layout, pose and constants, in its own draw state; moving only the face
// remakes only its object.
void AttachmentBuild(std::shared_ptr<NativeRenderBackend> backend) {
  SkinnedFixture fixture(backend);
  const auto layout=Layout(0x1000,true,3,{Mesh(0,true,false,{Batch(0x2000,{0x3000})})});
  const auto face=Layout(0x1800,true,2,{Mesh(0,true,false,{Batch(0x2800,{0x3000})})});
  auto entry=Entry(1,{0,0,100},1,layout);
  entry->attachments.push_back({{face->instance,face},0x1636,Pose(2)});
  NativeRenderRegistrySnapshot snapshot;
  snapshot.entries.push_back(entry);
  const auto camera=MakeCamera();
  const auto pass=fixture.Pass();
  auto published=std::make_shared<NativeSceneGroupMaterial>();
  published->program=fixture.program; published->constants=fixture.constants;
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t) { return std::shared_ptr<const NativeSceneGroupMaterial>(published); };
  sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { return fixture.geometry; };
  sources.generation=[] { return uint64_t(1); };
  NativeFullFrameModels models;
  const auto check=[&](const char* name,uint64_t derived,uint64_t reused) {
    const auto frame=models.Build(snapshot,camera,pass,sources);
    Require(frame.plan.opaque.size()==2 && frame.plan.opaque[1].attachment==0 && frame.stats.drawn==2 && frame.stats.draws==2 &&
      frame.stats.derived==derived && frame.stats.reused==reused && models.item_states()==2,name);
    auto constants=published->constants;
    for(auto& constant:constants) camera.pass.Apply(constant);
    std::vector<const NativeSceneInstance*> drawn;
    for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances) drawn.push_back(object.get());
    const auto refs=OrderNativeFullFrameModelDraws(frame.plan.opaque,true);
    Require(drawn.size()==refs.size(),name);
    for(size_t d=0;d<refs.size();++d) {
      const auto& item=frame.plan.opaque[refs[d].item];
      const auto values=NativeFullFrameModelConstantsFor(NativeFullFrameModelItemLayout(item),**NativeFullFrameModelItemPose(item).first,
        pass.palette_limit);
      const auto& material=*drawn[d]->object.material;
      NativeBackendSampler* sampler=material.samplers().at(0).second;
      const std::array<NativeBackendSampler*,2> samplers{sampler,sampler};
      const auto full=fixture.Full(*material.pipeline(),constants,values.palette,samplers,material.blend_factor());
      Require(material.Equivalent(*full.material),"each draw binds its own item's palette (model or face)");
    }
  };
  check("the model and its face draw",2,0);
  check("an unchanged frame carries both",0,2);
  auto moved=std::make_shared<std::vector<NativePoseMatrix>>(*entry->attachments[0].pose);
  (*moved)[0][0]+=1;
  entry->attachments[0].pose=moved;
  check("a moved face remakes only its own object",1,1);
}
NativeRenderObjectConstant ObjectConstant(const char* name,std::array<float,4> value) {
  NativeRenderObjectConstant constant; constant.name=name;
  for(size_t i=0;i<4;++i) {
    const auto word=std::bit_cast<uint32_t>(value[i]);
    for(size_t b=0;b<4;++b) constant.registers[i*4+b]=uint8_t(word>>(24-b*8));
  }
  return constant;
}
NativeRenderConstants ObjectConstants(std::vector<NativeRenderObjectConstant> constants) {
  return std::make_shared<const std::vector<NativeRenderObjectConstant>>(std::move(constants));
}
// The guest's effect pool as a reference, written from the guest code and not
// from the native carry: 821A1730 -> 821A16D8 copies one float4 to the named
// value, which stays until the next store to it; each slot 4 stores, in
// order, its entry's constants (the LOD model's), then each part's. A draw
// reads the value at its slot 4's store point: the pool before the call with
// the item's own stores over it.
struct GuestPool {
  std::map<std::string,std::array<uint8_t,16>> values;
  void Store(const NativeRenderConstants& stores) {
    if(stores) for(const auto& store:*stores) values[store.name]=store.registers;
  }
  // Every call in order: what each entry's items see before their own stores.
  std::map<const NativeRenderEntry*,std::map<std::string,std::array<uint8_t,16>>> Run(
      const std::vector<const NativeRenderEntry*>& calls) {
    std::map<const NativeRenderEntry*,std::map<std::string,std::array<uint8_t,16>>> before;
    for(const auto* entry:calls) {
      before[entry]=values;
      Store(entry->constants);
      for(const auto& attachment:entry->attachments) Store(attachment.constants);
    }
    return before;
  }
};
// The pass constants with what the pool holds for a draw bound over the
// globals of those names (the first register), as the guest activation reads them.
std::vector<NativeSceneMaterialInputs::Constant> GuestBound(std::vector<NativeSceneMaterialInputs::Constant> constants,
    std::map<std::string,std::array<uint8_t,16>> pool,const NativeRenderConstants& own) {
  if(own) for(const auto& store:*own) pool[store.name]=store.registers;
  for(auto& constant:constants) {
    if(!constant.global || constant.registers.size()<16) continue;
    const auto found=pool.find(constant.name);
    if(found!=pool.end()) std::copy(found->second.begin(),found->second.end(),constant.registers.begin());
  }
  return constants;
}
// 821A16D8 stores one float4 over the pool value: every global of the name
// (either stage) takes the object's 16 bytes over its first register and
// keeps the rest; locals and other names are untouched.
void ObjectConstantOverrides() {
  using Constant=NativeSceneMaterialInputs::Constant;
  const std::vector<Constant> pass{
    {false,"g_Highlight",std::vector<uint8_t>(16,0x11),true},
    {true,"g_Highlight",std::vector<uint8_t>(32,0x22),true},
    {true,"g_Time",std::vector<uint8_t>(16,0x33),false},     // A local of the name: not the pool's.
    {false,"g_Other",std::vector<uint8_t>(16,0x44),true},
    {false,"g_Time",{},true}};                               // No register: nothing to bind.
  const std::vector<NativeRenderObjectConstant> objects{ObjectConstant("g_Highlight",{1,2,3,4}),ObjectConstant("g_Time",{5,6,7,8})};
  const auto replaced=NativeFullFrameModelObjectConstants(pass,objects);
  Require(replaced.size()==2 && !replaced[0].pixel && replaced[1].pixel && replaced[0].name=="g_Highlight" &&
    replaced[1].name=="g_Highlight" && replaced[1].global,"both stages' globals of the name, in pass order");
  Require(std::equal(objects[0].registers.begin(),objects[0].registers.end(),replaced[0].registers.begin()) &&
    replaced[1].registers.size()==32 && std::equal(objects[0].registers.begin(),objects[0].registers.end(),replaced[1].registers.begin()) &&
    std::all_of(replaced[1].registers.begin()+16,replaced[1].registers.end(),[](uint8_t b) { return b==0x22; }),
    "the first register is the object's, the rest the published bytes");
  Require(NativeFullFrameModelObjectConstants(pass,{}).empty(),"no object constants replace nothing");
  // An item's set: its attachment's, else the entry's (model and instanced).
  auto entry=Entry(1,{0,0,100});
  entry->constants=ObjectConstants({objects[0]});
  const auto face=Layout(0x4000,false,1,{Mesh(0,false,true,{Batch(0x4100,{0x4200})})});
  entry->attachments.push_back({{0x1588,face},0x1636,Pose(1)});
  entry->attachments[0].constants=ObjectConstants(objects);
  NativeRenderRegistrySnapshot snapshot; snapshot.entries.push_back(entry);
  const auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.opaque.size()==2 && NativeFullFrameModelItemConstants(plan.opaque[0])==entry->constants &&
    NativeFullFrameModelItemConstants(plan.opaque[1])==entry->attachments[0].constants,"an item's constants");
}
// A rigid program reading g_Highlight and g_Time (both globals, one float4
// each) over one quad, its published material and a one-bone layout.
struct ObjectFixture {
  std::shared_ptr<NativeSceneMaterialProgram> program;
  std::unique_ptr<NativeIndexedMesh> mesh;
  std::shared_ptr<const NativeIndexedMesh::RetainedDraw> geometry;
  std::shared_ptr<NativeSceneGroupMaterial> published;
  std::shared_ptr<const NativeModelLayout> layout;
};
ObjectFixture MakeObjectFixture(std::shared_ptr<NativeRenderBackend> backend) {
  ObjectFixture fixture;
  auto program=std::make_shared<NativeSceneMaterialProgram>();
  {
    Effect effect;
    effect.source=R"(
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float4 g_Highlight;
      float4 g_Time;
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; o.position=mul(mul(float4(position,1),g_mWorld),g_mViewProjection);
        o.color=g_Highlight+g_Time; return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )";
    program->backend=backend;
    program->vertex=program->reversed_vertex=CompileNativeShader(nullptr,effect,{false,"VS","vs_3_0"},"object-constants.fx");
    program->pixel=CompileNativeShader(nullptr,effect,{true,"PS","ps_3_0"},"object-constants.fx");
    NativeBackendTextureDesc texture; texture.width=texture.height=1; texture.format=DXGI_FORMAT_R8G8B8A8_UNORM;
    const uint8_t white[]{255,255,255,255};
    program->inputs.textures.push_back({"image"}); program->inputs.textures.push_back({"imageSampler"});
    program->textures={backend->CreateTexture(texture,white),{}};
  }
  std::vector<uint8_t> declaration(12),vertices(48),indices{0,0,0,1,0,2,0,0,0,2,0,3};
  SkinnedFixture::Word(declaration,4,0x2a23b9);
  const float points[]{-.125f,-.25f,.5f, -.125f,.25f,.5f, .125f,.25f,.5f, .125f,-.25f,.5f};
  for(size_t i=0;i<12;++i) SkinnedFixture::Word(vertices,i*4,std::bit_cast<uint32_t>(points[i]));
  fixture.mesh=std::make_unique<NativeIndexedMesh>(*backend,program->vertex,declaration,12,vertices,indices,2);
  const auto geometry=std::make_shared<const NativeIndexedMesh::RetainedDraw>(fixture.mesh->RetainDraw(backend,0,6));
  auto published=std::make_shared<NativeSceneGroupMaterial>();
  published->program=program;
  published->constants={{false,"g_mWorld",SkinnedFixture::Floats({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}),true},
    {false,"g_mViewProjection",SkinnedFixture::Floats({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}),true},
    {false,"g_Highlight",SkinnedFixture::Floats({.1f,.1f,.1f,0}),true},{false,"g_Time",SkinnedFixture::Floats({9,0,0,1}),true},
    {true,"tint",SkinnedFixture::Floats({1,1,1,1}),false}};
  const auto layout=Layout(0x1000,false,1,{Mesh(0,false,true,{Batch(0x2000,{0x3000})})});
  fixture.program=program; fixture.geometry=geometry; fixture.published=published; fixture.layout=layout;
  return fixture;
}
// Build's opaque order keeps a blending draw in its guest place: entries A, B,
// A, A where B's pass record resolves to a material that blends (op 0x3c,
// 821352E8's alpha blend enable). Grouped on (pass index, batch, pass record)
// alone B would draw last, over every A; kept, the A before it draws first
// and the two after it are grouped (adjacent: one instanced draw).
void BlendingKeepsItsPlace(std::shared_ptr<NativeRenderBackend> backend) {
  auto fixture=MakeObjectFixture(backend);
  auto blending_program=std::make_shared<NativeSceneMaterialProgram>(*fixture.program);
  blending_program->inputs.state_overrides={{0x3c,1},{0x48,6},{0x4c,7}};  // Enable; SRCALPHA/INVSRCALPHA as the effects set them.
  auto blending=std::make_shared<NativeSceneGroupMaterial>(*fixture.published);
  blending->program=blending_program;
  const auto a=fixture.layout;
  const auto b=Layout(0x1800,false,1,{Mesh(0,false,true,{Batch(0x2800,{0x3800})})});
  NativeRenderRegistrySnapshot snapshot;
  for(uint32_t i=0;i<4;++i) snapshot.entries.push_back(Entry(i+1,{float(i),0,100},1,i==1?b:a));
  const auto camera=MakeCamera();
  SkinnedFixture skinned(backend);
  auto pass=skinned.Pass();
  pass.gather.objects={1,2,3,4};
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t record) {
    return std::shared_ptr<const NativeSceneGroupMaterial>(record==0x3800?blending:fixture.published);
  };
  sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { return fixture.geometry; };
  sources.generation=[] { return uint64_t(1); };
  NativeFullFrameModels models;
  for(int frame_index=0;frame_index<2;++frame_index) {  // Resolved, then from the cached rows.
    const auto frame=models.Build(snapshot,camera,pass,sources);
    Require(frame.stats.drawn==4 && frame.stats.draws==4 && frame.stats.failed==0,"four entries drawn");
    std::vector<bool> blends;
    for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances)
      blends.push_back(DecodeNativeRenderState(object->object.material->pipeline()->identity_state).blend_enable);
    Require(blends==std::vector<bool>{false,true,false,false},"the blending draw keeps its guest place");
    const auto refs=OrderNativeFullFrameModelDraws(frame.plan.opaque,true,
      [](const NativeFullFrameModelDrawRef& ref) { return ref.draw.pass==0x3800; });
    Require(refs.size()==4 && refs[0].item==0 && refs[1].item==1 && refs[2].item==2 && refs[3].item==3,
      "Build's order is OrderNativeFullFrameModelDraws' with the blending draws named");
  }
}
// Build with per-object constants against full captures: a rigid draw
// captures the row's constants with the pool's values at its slot 4 bound
// (GuestPool: the stores earlier in call order, this frame's and the previous
// frame's, its own over them) against the row's pipeline half; a draw no
// store reaches shares the row's material; a skinned draw rebinds them with
// its palette. Unchanged values carry the objects, a new pointer to equal
// values too; a moved value remakes the draws that see it only.
void ObjectConstantBuild(std::shared_ptr<NativeRenderBackend> backend) {
  auto fixture=MakeObjectFixture(backend);
  const auto& program=fixture.program; const auto& geometry=fixture.geometry;
  const auto& published=fixture.published; const auto& layout=fixture.layout;
  NativeRenderRegistrySnapshot snapshot;
  std::vector<std::shared_ptr<NativeRenderEntry>> entries;
  for(uint32_t i=0;i<3;++i) { entries.push_back(Entry(i+1,{float(i),0,100},1,layout)); snapshot.entries.push_back(entries.back()); }
  entries[0]->constants=ObjectConstants({ObjectConstant("g_Highlight",{1,0,0,1})});
  entries[2]->constants=ObjectConstants({ObjectConstant("g_Highlight",{0,1,0,1}),ObjectConstant("g_Time",{2,0,0,1}),
    ObjectConstant("g_NotInTheShader",{3,3,3,3})});
  const auto camera=MakeCamera();
  SkinnedFixture skinned(backend);
  const auto pass=skinned.Pass();
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t) { return std::shared_ptr<const NativeSceneGroupMaterial>(published); };
  sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { return geometry; };
  sources.generation=[] { return uint64_t(1); };
  NativeFullFrameModels models;
  GuestPool guest;
  const auto check=[&](const char* name,uint64_t derived,uint64_t reused,uint64_t object_constants,uint64_t carried) {
    const auto frame=models.Build(snapshot,camera,pass,sources);
    Require(frame.stats.drawn==3 && frame.stats.draws==3 && frame.stats.failed==0 && frame.stats.derived==derived &&
      frame.stats.reused==reused && frame.stats.object_constants==object_constants && frame.stats.carried==carried,name);
    Require(frame.plan.calls.size()==3 && frame.plan.calls[0]==entries[0].get() && frame.plan.calls[2]==entries[2].get(),
      "every entry's slot 4 is called, in gather (here snapshot) order");
    const auto before=guest.Run(frame.plan.calls);
    auto constants=published->constants;
    for(auto& constant:constants) camera.pass.Apply(constant);
    std::vector<const NativeSceneInstance*> drawn;
    for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances) drawn.push_back(object.get());
    const auto refs=OrderNativeFullFrameModelDraws(frame.plan.opaque,true);
    Require(drawn.size()==refs.size() && drawn.size()==3,name);
    for(size_t d=0;d<refs.size();++d) {
      const auto& item=frame.plan.opaque[refs[d].item];
      const auto bound=GuestBound(constants,before.at(item.entry),item.entry->constants);
      const auto& material=*drawn[d]->object.material;
      NativeBackendSampler* sampler=material.samplers().at(0).second;
      const std::array<NativeBackendSampler*,2> samplers{sampler,sampler};
      auto full=program->Capture(*material.pipeline(),false,bound,samplers,material.blend_factor(),false);
      const auto values=NativeFullFrameModelConstantsFor(*layout,*item.entry->pose,pass.palette_limit);
      ApplyNativeScenePublishedWorld(full,values.worlds[refs[d].draw.mesh]);
      Require(material.Equivalent(*full.material) && !std::memcmp(drawn[d]->object.world.data(),full.world.data(),sizeof(full.world)),
        "a rigid draw's material is the full capture of the pool its slot 4 sees");
    }
  };
  // Frame 1 starts from nothing stored: entry 0 its own g_Highlight, entry 1
  // (no stores) entry 0's, entry 2 its own pair.
  check("rigid draws with their own and a carried constant",3,0,3,1);
  // Frame 2 starts from what frame 1 left (entry 2's g_Time too): entries 0
  // and 1 now bind it as well; entry 2 sees only its own.
  check("the previous frame's stores reach the next frame's first draws",2,1,2,2);
  check("an unchanged frame carries them",0,3,0,0);
  {
    // Coverage census: every drawn item is a covered mark; a pass record
    // without a program leaves each item uncovered (missing program).
    auto counted=pass; counted.census=true;
    NativeFullFrameModels counting;
    const auto frame=counting.Build(snapshot,camera,counted,sources);
    Require(frame.census.size()==3 && std::all_of(frame.census.begin(),frame.census.end(),[](const NativeCoverageMark& mark) {
      return mark.status==NativeCoverageStatus::Covered && std::string_view(mark.reason)=="models";
    }),"drawn items are covered marks");
    Require(NativeFullFrameModels{}.Build(snapshot,camera,pass,sources).census.empty(),"no build marks unless asked");
    NativeFullFrameModels missing;
    auto without=sources;
    without.program=[](uint32_t) { return std::shared_ptr<const NativeSceneGroupMaterial>(); };
    const auto dropped=missing.Build(snapshot,camera,counted,without);
    Require(dropped.stats.drawn==0 && dropped.census.size()==3 && std::all_of(dropped.census.begin(),dropped.census.end(),
      [](const NativeCoverageMark& mark) {
        return mark.status==NativeCoverageStatus::Uncovered && std::string_view(mark.reason)=="models_missing_program";
      }),"items without a program are uncovered marks");
    // Interpolating, entries outside the frustum at their tick's bound but
    // inside at the previous tick's are drawn: covered marks, and no plan mark.
    NativeRenderRegistrySnapshot moved;
    for(const auto& entry:entries) {
      auto copy=std::make_shared<NativeRenderEntry>(*entry);
      copy->bound_motion={true,21,copy->centre,copy->axes,copy->radius};
      copy->centre[0]+=100000;
      moved.entries.push_back(copy);
    }
    auto interpolated=counted; interpolated.motion={21,.5f,1,true,true};
    NativeFullFrameModels previous;
    const auto drawn=previous.Build(moved,camera,interpolated,sources);
    Require(drawn.stats.drawn==3 && drawn.plan.stats.previous==3 && drawn.plan.calls.empty() && drawn.plan.census.empty() &&
      drawn.census.size()==3 && std::all_of(drawn.census.begin(),drawn.census.end(),[](const NativeCoverageMark& mark) {
        return mark.status==NativeCoverageStatus::Covered && std::string_view(mark.reason)=="models";
      }),"entries drawn at their previous bound are covered marks");
    auto locked=counted; locked.motion={21,.5f,1,false,false};
    const auto culled=NativeFullFrameModels{}.Build(moved,camera,locked,sources);
    Require(culled.stats.drawn==0 && culled.census.empty() && culled.plan.stats.frustum==3,"locked mode drew a previous bound");
  }
  entries[0]->constants=ObjectConstants({ObjectConstant("g_Highlight",{1,0,0,1})});
  check("a new set of equal values carries its object",0,3,0,0);
  entries[0]->constants=ObjectConstants({ObjectConstant("g_Highlight",{.5f,0,0,1})});
  check("a moved value remakes the draws that see it",2,1,2,2);
  entries[2]->constants.reset();
  check("constants gone: the draw sees the carried pool",1,2,1,1);
  check("and keeps it while nothing moves",0,3,0,0);
  // Skinned: the palette and the object constant rebind together.
  const auto skinned_layout=Layout(0x5000,true,3,{Mesh(0,true,false,{Batch(0x6000,{0x7000})})});
  auto character=Entry(9,{0,0,100},1,skinned_layout);
  character->constants=ObjectConstants({ObjectConstant("g_vLights",{4,5,6,7})});
  auto plain=Entry(10,{1,0,100},1,skinned_layout);
  NativeRenderRegistrySnapshot characters;
  characters.entries.push_back(character); characters.entries.push_back(plain);
  auto skinned_published=std::make_shared<NativeSceneGroupMaterial>();
  skinned_published->program=skinned.program; skinned_published->constants=skinned.constants;
  NativeFullFrameModelSources skinned_sources;
  skinned_sources.program=[&](uint32_t) { return std::shared_ptr<const NativeSceneGroupMaterial>(skinned_published); };
  skinned_sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { return skinned.geometry; };
  skinned_sources.generation=[] { return uint64_t(1); };
  NativeFullFrameModels skinned_models;
  const auto frame=skinned_models.Build(characters,camera,pass,skinned_sources);
  // The plain character draws after the one that stores: it sees its value.
  Require(frame.stats.drawn==2 && frame.stats.palettes==2 && frame.stats.object_constants==2 && frame.stats.carried==1,
    "skinned draws with a constant");
  GuestPool skinned_guest;
  const auto before=skinned_guest.Run(frame.plan.calls);
  auto constants=skinned.constants;
  for(auto& constant:constants) camera.pass.Apply(constant);
  std::vector<const NativeSceneInstance*> drawn;
  for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances) drawn.push_back(object.get());
  const auto refs=OrderNativeFullFrameModelDraws(frame.plan.opaque,true);
  Require(drawn.size()==2 && refs.size()==2,"two skinned draws");
  for(size_t d=0;d<2;++d) {
    const auto& item=frame.plan.opaque[refs[d].item];
    const auto bound=GuestBound(constants,before.at(item.entry),item.entry->constants);
    const auto values=NativeFullFrameModelConstantsFor(*skinned_layout,*item.entry->pose,pass.palette_limit);
    const auto& material=*drawn[d]->object.material;
    NativeBackendSampler* sampler=material.samplers().at(0).second;
    const std::array<NativeBackendSampler*,2> samplers{sampler,sampler};
    const auto full=skinned.Full(*material.pipeline(),bound,values.palette,samplers,material.blend_factor());
    Require(material.Equivalent(*full.material),"a skinned draw binds its palette and its object's constants");
  }
}
// Rigid draws with per-object constants over frames, against full captures:
// each row and set of bound values is patched once from the row's object
// capture and interned, shared by the draws that bind the same values, and
// kept while used (a moved pose remakes the object over the kept material);
// a recaptured row patches again; a row where another constant binds a
// variable of a pool name (a local of the name) captures each in full.
void ObjectPatches(std::shared_ptr<NativeRenderBackend> backend) {
  auto fixture=MakeObjectFixture(backend);
  std::vector<std::shared_ptr<NativeRenderEntry>> entries;
  for(uint32_t i=0;i<4;++i) entries.push_back(Entry(i+1,{float(i),0,100},1,fixture.layout));
  entries[0]->constants=ObjectConstants({ObjectConstant("g_Highlight",{1,0,0,1})});
  entries[1]->constants=ObjectConstants({ObjectConstant("g_Highlight",{1,0,0,1})});
  entries[2]->constants=ObjectConstants({ObjectConstant("g_Highlight",{0,1,0,1})});
  const auto snapshot=[&] {
    NativeRenderRegistrySnapshot result;
    for(const auto& entry:entries) result.entries.push_back(entry);
    return result;
  };
  auto camera=MakeCamera();
  SkinnedFixture skinned(backend);
  auto pass=skinned.Pass();
  pass.gather.objects={1,2,3,4};
  auto published=fixture.published;
  std::map<uint64_t,std::vector<std::shared_ptr<const NativeSceneMaterial>>> interned;
  size_t interns=0;
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t) { return std::shared_ptr<const NativeSceneGroupMaterial>(published); };
  sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { return fixture.geometry; };
  uint64_t generation=1;
  sources.generation=[&] { return generation; };
  sources.intern=[&](std::shared_ptr<const NativeSceneMaterial> material) {
    ++interns;
    auto& bucket=interned[material->fingerprint()];
    for(const auto& known:bucket) if(known->pipeline()==material->pipeline() && known->Equivalent(*material)) return known;
    bucket.push_back(material);
    return material;
  };
  NativeFullFrameModels models;
  GuestPool guest;
  std::vector<const NativeSceneMaterial*> last;
  const auto check=[&](const char* name,uint64_t derived,uint64_t patches,uint64_t captures) {
    const auto frame=models.Build(snapshot(),camera,pass,sources);
    Require(frame.stats.drawn==4 && frame.stats.draws==4 && frame.stats.failed==0 && frame.stats.derived==derived &&
      frame.stats.object_patches==patches && frame.stats.object_captures==captures,name);
    const auto before=guest.Run(frame.plan.calls);
    auto constants=published->constants;
    for(auto& constant:constants) camera.pass.Apply(constant);
    std::vector<const NativeSceneInstance*> drawn;
    for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances) drawn.push_back(object.get());
    const auto refs=OrderNativeFullFrameModelDraws(frame.plan.opaque,true);
    Require(drawn.size()==4 && refs.size()==4,name);
    last.assign(4,nullptr);
    for(size_t d=0;d<refs.size();++d) {
      const auto& item=frame.plan.opaque[refs[d].item];
      const auto bound=GuestBound(constants,before.at(item.entry),item.entry->constants);
      const auto& material=*drawn[d]->object.material;
      NativeBackendSampler* sampler=material.samplers().at(0).second;
      const std::array<NativeBackendSampler*,2> samplers{sampler,sampler};
      auto full=fixture.program->Capture(*material.pipeline(),false,bound,samplers,material.blend_factor(),false);
      full.material=sources.intern(full.material);
      Require(drawn[d]->object.material==full.material,"a patched draw's material is the interned full capture");
      last[item.entry->object-1]=drawn[d]->object.material.get();
    }
    // Entries 0 and 1 bind the same value, and so do 2 and 3 (3 sees 2's store).
    Require(last[0]==last[1] && last[2]==last[3] && last[0]!=last[2],"draws binding the same values share their material");
  };
  check("each row and value set is patched once",4,2,0);
  check("an unchanged frame carries every object",0,0,0);
  const auto kept=last;
  auto moved=std::make_shared<std::vector<NativePoseMatrix>>(*entries[0]->pose); (*moved)[0][12]+=1; entries[0]->pose=moved;
  check("a moved pose remakes its object over the kept material",1,0,0);
  Require(last==kept,"the kept material");
  entries[2]->constants=ObjectConstants({ObjectConstant("g_Highlight",{0,0,1,1})});
  check("a moved value patches its set again",2,1,0);
  // A republished material with a moved constant: the row's capture and so
  // every per-object material is made again.
  auto republished=std::make_shared<NativeSceneGroupMaterial>(*published);
  republished->constants[4].registers[1]^=0x10;
  published=republished; ++generation;
  check("a recaptured row patches again",4,2,0);
  // A local of a pool name in the same stage binds the same variable: full captures.
  auto local=std::make_shared<NativeSceneGroupMaterial>(*published);
  local->constants.push_back({false,"g_Highlight",SkinnedFixture::Floats({.25f,.25f,.25f,1}),false});
  published=local; ++generation;
  NativeFullFrameModels shadowed;
  const auto frame=shadowed.Build(snapshot(),camera,pass,sources);
  Require(frame.stats.drawn==4 && frame.stats.object_patches==0 && frame.stats.object_captures==4,
    "a row with a local of a pool name is captured in full");
}
// 821A5080's slot-4 call order: the mode-0 entries as the walks gather them
// (820B4038 -> 821C0C00 calls slot 4 at once), then the filed ones in
// 821A3BA0's order (key descending, ties in filing = gather order); a hidden,
// culled or bucket-0 entry is never called, an unposed one is. Unlisted
// entries (the octree's) are gathered at the gather's `unlisted` position.
void PoolCallOrder() {
  const auto camera=MakeCamera();
  NativeRenderRegistrySnapshot snapshot;
  const auto add=[&](uint32_t object,float z,int32_t mode) {
    auto entry=Entry(object,{0,0,z}); entry->mode=mode; entry->sort_bias=1; entry->cull_distance=1e6f;
    snapshot.entries.push_back(entry);
    return entry;
  };
  const auto a=add(10,100,0);
  const auto b=add(20,1000,1);
  const auto c=add(30,1000,1);               // b's key: the gather order decides.
  const auto d=add(40,100,0); d->hidden=true;
  const auto e=add(50,100,1);                // Key 100: bucket 0, never called.
  const auto f=add(60,100,0); f->pose.reset();  // Called, not drawn.
  const auto g=add(70,-50,0);                // Culled.
  const auto h=add(80,100,0);                // Unlisted.
  NativeFullFrameModelGather gather;
  gather.objects={60,30,10,20,40,50,70};
  gather.unlisted=1;
  const auto plan=PlanNativeFullFrameModels(snapshot,camera,gather);
  const std::vector<const NativeRenderEntry*> calls{f.get(),h.get(),a.get(),c.get(),b.get()};
  Require(plan.calls==calls && plan.stats.calls==5,"slot-4 calls: mode 0 in gather order, then the filed ones by key and gather order");
  Require(plan.stats.unlisted==1,"entries outside the gather are counted");
  Require(plan.opaque.size()==2 && plan.opaque[0].entry==h.get() && plan.opaque[1].entry==a.get(),"opaque items in gather order");
  Require(plan.transparent.size()==2 && plan.transparent[0].entry==c.get() && plan.transparent[1].entry==b.get(),
    "equal keys draw in gather order");
  // Without a gather order: snapshot order.
  const auto plain=PlanNativeFullFrameModels(snapshot,camera);
  const std::vector<const NativeRenderEntry*> unordered{a.get(),f.get(),h.get(),b.get(),c.get()};
  Require(plain.calls==unordered && plain.stats.unlisted==8,"no gather order: snapshot order");
  // Unlisted past the end (no map manager): after every listed object.
  gather.unlisted=UINT32_MAX;
  const auto last=PlanNativeFullFrameModels(snapshot,camera,gather);
  Require(last.calls[0]==f.get() && last.calls[1]==a.get() && last.calls[2]==h.get(),"unlisted entries after the listed ones");
}
// The carry against GuestPool: each call sees the pool its predecessors
// left; an entry's stores, then its parts' (attachment constants, cumulative
// as the registry publishes them), in order; a call with no stores shares
// the state object; the end is what the last store left.
void PoolCarry() {
  const auto store=[](std::vector<NativeRenderObjectConstant> values) { return ObjectConstants(std::move(values)); };
  auto e1=Entry(1,{0,0,100}),e2=Entry(2,{0,0,100}),e3=Entry(3,{0,0,100}),e4=Entry(4,{0,0,100});
  e1->constants=store({ObjectConstant("g_Highlight",{1,0,0,1})});
  // Two parts: 820F01E8 stores its own pair before each part's draw.
  e1->attachments.push_back({{0x1100,nullptr},0x1144,Pose(1)});
  e1->attachments.back().constants=store({ObjectConstant("g_Highlight",{1,0,0,1}),ObjectConstant("g_Time",{2,0,0,1})});
  e1->attachments.push_back({{0x1200,nullptr},0x1244,Pose(1)});
  e1->attachments.back().constants=store({ObjectConstant("g_Highlight",{1,0,0,1}),ObjectConstant("g_Time",{3,0,0,1})});
  e3->constants=store({ObjectConstant("g_Highlight",{4,0,0,1})});
  // C_Tank: the LOD model and weapons store nothing, each tread its g_Scroll.
  e4->attachments.push_back({{0x2100,nullptr},0x2144,Pose(1)});
  e4->attachments.push_back({{0x2200,nullptr},0x2244,Pose(1)});
  e4->attachments.back().constants=store({ObjectConstant("g_Scroll",{-5,0,0,1})});
  NativeFullFrameModelPlan plan;
  plan.calls={e1.get(),e2.get(),e3.get(),e4.get()};
  const std::vector<NativeRenderObjectConstant> start{ObjectConstant("g_Scroll",{9,0,0,1})};
  const auto carry=CarryNativeFullFrameModelPool(plan,start);
  GuestPool guest;
  for(const auto& value:start) guest.values[value.name]=value.registers;
  const auto before=guest.Run(plan.calls);
  for(const auto* entry:plan.calls) {
    const auto& state=carry.before.at(entry);
    Require(state!=nullptr,"a started pool is never empty");
    std::map<std::string,std::array<uint8_t,16>> values;
    for(const auto& value:*state) values[value.name]=value.registers;
    Require(values==before.at(entry),"each call sees the pool its predecessors left");
  }
  Require(carry.before.at(e2.get())==carry.before.at(e3.get()),"a call without stores shares the state");
  Require(carry.before.at(e1.get())!=carry.before.at(e2.get()),"stores make a new state");
  std::map<std::string,std::array<uint8_t,16>> end;
  for(const auto& value:carry.end) end[value.name]=value.registers;
  Require(end==guest.values && carry.end.size()==3 && carry.end[0].name=="g_Scroll" && carry.end[1].name=="g_Highlight" &&
    carry.end[2].name=="g_Time","the end is the last stores, names in first-store order");
  // What an item draws with: the pool before its entry with its own stores over it.
  const auto effective=NativeFullFrameModelEffectiveConstants(carry.before.at(e4.get()),e4->attachments[1].constants);
  Require(effective.size()==3 && effective[0].name=="g_Scroll" && effective[0].registers==ObjectConstant("g_Scroll",{-5,0,0,1}).registers &&
    effective[1].registers==ObjectConstant("g_Highlight",{4,0,0,1}).registers,"a tread's scroll over the carried pool");
  const auto body=NativeFullFrameModelEffectiveConstants(carry.before.at(e4.get()),e4->constants);
  Require(body.size()==3 && body[0].registers==start[0].registers,"the tank body sees the carried scroll");
  // Nothing stored and nothing started: no state.
  NativeFullFrameModelPlan quiet; quiet.calls={e2.get()};
  const auto empty=CarryNativeFullFrameModelPool(quiet,{});
  Require(!empty.before.at(e2.get()) && empty.end.empty() && NativeFullFrameModelEffectiveConstants(nullptr,nullptr).empty(),
    "an empty pool binds nothing");
}
// ReadNativeFullFrameModelGather over a synthetic owner: the owner+44 list's
// managers in order; 820D4850 managers' +48 lists, the map manager's +372
// list then the octree's position; other managers nothing; a second visit
// is skipped (the obj+48 stamp); a list that never ends throws.
struct GatherMemory {
  std::map<uint32_t,uint32_t> words;
  uint32_t Word(uint32_t address) const {
    const auto found=words.find(address);
    if(found==words.end()) throw std::runtime_error("unmapped gather word");
    return found->second;
  }
  // A list at `list` holding `objects`: nodes from `nodes` 16 bytes apart, the end marker `end`.
  void List(uint32_t list,uint32_t nodes,uint32_t end,std::vector<uint32_t> objects) {
    words[list]=objects.empty()?end:nodes; words[list+12]=end;
    for(size_t i=0;i<objects.size();++i) {
      const auto node=nodes+uint32_t(i)*16;
      words[node]=i+1<objects.size()?node+16:end; words[node+8]=objects[i];
    }
  }
  void Manager(uint32_t manager,uint32_t vtable,uint32_t slot2) { words[manager]=vtable; words[vtable+8]=slot2; }
};
void GatherWalk() {
  GatherMemory memory;
  const uint32_t owner=0x1000;
  memory.List(owner+kNativeGatherWorldList,0x2000,0x2F00,{0x3000,0x3100,0x3200,0x3300});
  memory.Manager(0x3000,0x5000,kNativeGatherObjectSlot2);   // Game objects.
  memory.Manager(0x3100,0x5100,kNativeGatherMapSlot2);      // Map objects.
  memory.Manager(0x3200,0x5200,0x820B3610u);                // Map effects: gathers nothing here.
  memory.Manager(0x3300,0x5300,kNativeGatherObjectSlot2);   // Boss objects.
  memory.List(0x3000+kNativeGatherObjectList,0x4000,0x4F00,{101,102});
  memory.List(0x3100+kNativeGatherMapList,0x4100,0x4FF0,{201,101});
  memory.List(0x3300+kNativeGatherObjectList,0x4200,0x4FE0,{});
  const auto gather=ReadNativeFullFrameModelGather(memory,owner);
  Require(gather.objects==std::vector<uint32_t>{101,102,201} && gather.unlisted==3,
    "managers in world-list order, lists in order, first visits only, the octree after the map list");
  memory.words[0x4000]=0x4000;  // A node linking to itself.
  bool threw=false;
  try { ReadNativeFullFrameModelGather(memory,owner); } catch(const std::exception&) { threw=true; }
  Require(threw,"a list that does not end throws");
}
// The carry across frames, views and guest renders, through Build: a reader
// R (no stores) gathered before a writer W (g_Highlight = its tick's value).
// Each advancing frame R sees W's previous tick; a render-only frame of the
// same tick sees what that tick's frame saw (never its own W); a second view
// sees the first view's W; after guest renders the carry takes the guest
// pool's value; a view before any store and without a pool keeps the
// published value.
void PoolCarryFrames(std::shared_ptr<NativeRenderBackend> backend) {
  const auto fixture=MakeObjectFixture(backend);
  auto reader=Entry(1,{0,0,100},1,fixture.layout),writer=Entry(2,{1,0,100},1,fixture.layout);
  NativeRenderRegistrySnapshot snapshot;
  snapshot.entries={reader,writer};
  const auto camera=MakeCamera();
  SkinnedFixture skinned(backend);
  auto pass=skinned.Pass();
  pass.gather.objects={1,2};
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t) { return std::shared_ptr<const NativeSceneGroupMaterial>(fixture.published); };
  sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { return fixture.geometry; };
  sources.generation=[] { return uint64_t(1); };
  std::optional<std::array<uint8_t,16>> guest_pool;
  pass.pool=[&](const std::string& name) -> std::optional<std::array<uint8_t,16>> {
    return name=="g_Highlight"?guest_pool:std::nullopt;
  };
  NativeFullFrameModels models;
  auto published=fixture.published->constants;
  for(auto& constant:published) camera.pass.Apply(constant);
  // Whether R's draw is the full capture of the published constants with g_Highlight = value (none: unbound).
  const auto reader_sees=[&](const NativeFullFrameModelFrame& frame,std::optional<std::array<float,4>> value) {
    const auto refs=OrderNativeFullFrameModelDraws(frame.plan.opaque,true);
    std::vector<const NativeSceneInstance*> drawn;
    for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances) drawn.push_back(object.get());
    Require(drawn.size()==2 && refs.size()==2 && frame.stats.drawn==2,"both draw");
    for(size_t d=0;d<2;++d) {
      if(frame.plan.opaque[refs[d].item].entry!=reader.get()) continue;
      auto constants=published;
      if(value) for(auto& constant:constants)
        if(constant.name=="g_Highlight") std::copy_n(ObjectConstant("g_Highlight",*value).registers.begin(),16,constant.registers.begin());
      const auto& material=*drawn[d]->object.material;
      NativeBackendSampler* sampler=material.samplers().at(0).second;
      const std::array<NativeBackendSampler*,2> samplers{sampler,sampler};
      const auto full=fixture.program->Capture(*material.pipeline(),false,constants,samplers,material.blend_factor(),false);
      return material.Equivalent(*full.material);
    }
    return false;
  };
  const auto tick=[&](float value,bool advancing,uint32_t view=0) {
    writer->constants=ObjectConstants({ObjectConstant("g_Highlight",{value,0,0,1})});
    pass.tick_frame=advancing; pass.view=view;
    return models.Build(snapshot,camera,pass,sources);
  };
  auto frame=tick(1,true);
  Require(reader_sees(frame,std::nullopt) && frame.stats.carried==0,"the first frame: nothing stored before R");
  frame=tick(2,true);
  Require(reader_sees(frame,std::array<float,4>{1,0,0,1}) && frame.stats.carried==1,"R sees the previous tick's W");
  frame=tick(2,false);
  Require(reader_sees(frame,std::array<float,4>{1,0,0,1}),"a render-only frame sees what its tick's frame saw");
  frame=tick(2,false);
  Require(reader_sees(frame,std::array<float,4>{1,0,0,1}) && frame.stats.derived==0,"and keeps nothing it drew");
  frame=tick(2,false,1);
  Require(reader_sees(frame,std::array<float,4>{2,0,0,1}),"a second view sees the first view's stores");
  frame=tick(3,true);
  Require(reader_sees(frame,std::array<float,4>{2,0,0,1}),"the next tick sees the last advancing frame's W");
  // Guest renders ran (A/B): their stores are in the guest pool.
  guest_pool=ObjectConstant("g_Highlight",{7,0,0,1}).registers;
  pass.guest_frames=1;
  frame=tick(4,true);
  Require(reader_sees(frame,std::array<float,4>{7,0,0,1}) && frame.stats.reseeds==1,"after guest renders the guest pool's value");
  frame=tick(5,true);
  Require(reader_sees(frame,std::array<float,4>{4,0,0,1}) && frame.stats.reseeds==0,"then the carry again");
  // A pool that cannot be read keeps the carried value.
  guest_pool.reset(); pass.guest_frames=2;
  frame=tick(6,true);
  Require(reader_sees(frame,std::array<float,4>{5,0,0,1}) && frame.stats.reseeds==0,"an unreadable guest pool keeps the carry");
  // A writer gathered first: R sees this frame's store.
  pass.gather.objects={2,1};
  frame=tick(8,true);
  Require(reader_sees(frame,std::array<float,4>{8,0,0,1}),"gathered after W, R sees W's store of this frame");
}
std::string SameModelFrame(const NativeFullFrameModelFrame& a,const NativeFullFrameModelFrame& b);
// The draw states' carry rules, draw by draw: an unchanged frame and a moved
// camera carry every object (only the batch views move); a new pose pointer
// with the same values carries them; moved values remake only that item's;
// a new generation asks the providers once per pass record and batch value
// and carries the objects its sources did not change; a republished program
// with a moved constant remakes every object of its row.
void PersistentDraws(std::shared_ptr<NativeRenderBackend> backend) {
  SkinnedFixture fixture(backend);
  const auto layout=Layout(0x1000,true,3,{Mesh(0,true,false,{Batch(0x2000,{0x3000})}),Mesh(1,false,true,{Batch(0x2100,{0x3000})})});
  std::vector<std::shared_ptr<NativeRenderEntry>> entries;
  for(uint32_t i=0;i<3;++i) entries.push_back(Entry(i+1,{float(i),0,100},1,layout));
  const auto snapshot=[&] {
    NativeRenderRegistrySnapshot result;
    for(const auto& entry:entries) result.entries.push_back(entry);
    return result;
  };
  auto camera=MakeCamera();
  const auto vp=[&](float scale) { for(size_t i=0;i<16;++i) camera.pass.view_projection[i]=std::bit_cast<uint32_t>(i%5?0.f:scale); };
  vp(1.5f);
  const auto pass=fixture.Pass();
  uint64_t generation=1;
  int programs=0,geometries=0;
  auto published=std::make_shared<NativeSceneGroupMaterial>();
  published->program=fixture.program; published->constants=fixture.constants;
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t) { ++programs; return std::shared_ptr<const NativeSceneGroupMaterial>(published); };
  sources.geometry=[&](const NativeModelBatchLayout&,uint32_t) { ++geometries; return fixture.geometry; };
  sources.generation=[&] { return generation; };
  NativeFullFrameModels models;
  const auto objects=[](const NativeFullFrameModelFrame& frame) {
    std::vector<const NativeSceneInstance*> result;
    for(const auto& batch:frame.batches) for(const auto& object:batch.snapshot.instances) result.push_back(object.get());
    return result;
  };
  const auto first=models.Build(snapshot(),camera,pass,sources);
  const auto drawn=objects(first);
  Require(drawn.size()==6 && first.stats.derived==6 && first.stats.sourced==3 && programs==1 && geometries==2,
    "the first frame makes every object, asking once per pass record and batch value");
  const auto same=models.Build(snapshot(),camera,pass,sources);
  Require(objects(same)==drawn && same.stats.reused==6 && same.stats.derived==0 && same.stats.sourced==0 &&
    same.stats.rows==1 && same.stats.camera_rows==1 && programs==1 && geometries==2,"an unchanged frame carries every object");
  vp(3.f);
  const auto moved=models.Build(snapshot(),camera,pass,sources);
  Require(objects(moved)==drawn && moved.stats.derived==0 && moved.stats.camera_rows==1 &&
    !NativeSceneCameraIdentical(moved.batches[0].view,same.batches[0].view),"a moved camera carries the objects and moves the views");
  // Entry 0: a new pose object with the same values; entry 1: moved values.
  entries[0]->pose=std::make_shared<std::vector<NativePoseMatrix>>(*entries[0]->pose);
  auto pose=std::make_shared<std::vector<NativePoseMatrix>>(*entries[1]->pose); (*pose)[1][0]+=1; entries[1]->pose=pose;
  const auto posed=models.Build(snapshot(),camera,pass,sources);
  const auto reposed=objects(posed);
  size_t kept=0;
  for(const auto* object:reposed) kept+=std::count(drawn.begin(),drawn.end(),object);
  Require(posed.stats.derived==2 && posed.stats.reused==4 && kept==4,"only the moved pose's objects are made again");
  // A new generation with the same answers: asked once per pass record and
  // batch value, every object carried.
  ++generation;
  const auto regenerated=models.Build(snapshot(),camera,pass,sources);
  Require(objects(regenerated)==reposed && regenerated.stats.sourced==3 && programs==2 && geometries==4,
    "a new generation with the same sources carries the objects");
  // A republished program with a moved constant: the row is captured again
  // and all its objects are made again.
  auto republished=std::make_shared<NativeSceneGroupMaterial>(*published);
  republished->constants[3].registers[7]^=0x10;
  published=republished; ++generation;
  const auto recaptured=models.Build(snapshot(),camera,pass,sources);
  Require(recaptured.stats.captures==1 && recaptured.stats.derived==6 && recaptured.stats.reused==0,
    "a recaptured row makes its objects again");
  // Every frame above is a fresh build's.
  NativeFullFrameModels fresh;
  const auto reason=SameModelFrame(recaptured,fresh.Build(snapshot(),camera,pass,sources));
  Require(reason.empty(),"a persistent frame differs from a fresh build");
}
// Build over the host's memo (as the bridge wires it): an unchanged frame
// asks the providers only to validate, re-sources nothing and hands every
// kept draw to the audit; a republished program advances the generation, and
// re-sourcing is served from what the validation asked, with no fetch.
void MemoDrivenBuild(std::shared_ptr<NativeRenderBackend> backend) {
  SkinnedFixture fixture(backend);
  const auto layout=Layout(0x1000,true,3,{Mesh(0,true,false,{Batch(0x2000,{0x3000})}),Mesh(1,false,true,{Batch(0x2100,{0x3000})})});
  NativeRenderRegistrySnapshot snapshot;
  for(uint32_t i=0;i<3;++i) snapshot.entries.push_back(Entry(i+1,{float(i),0,100},1,layout));
  auto camera=MakeCamera();
  for(size_t i=0;i<16;++i) camera.pass.view_projection[i]=std::bit_cast<uint32_t>(i%5?0.f:1.5f);
  const auto pass=fixture.Pass();
  auto published=std::make_shared<NativeSceneGroupMaterial>();
  published->program=fixture.program; published->constants=fixture.constants;
  using Program=std::shared_ptr<const NativeSceneGroupMaterial>;
  using Geometry=std::shared_ptr<const NativeIndexedMesh::RetainedDraw>;
  using Input=std::pair<NativeModelBatchLayout,uint32_t>;
  NativeFullFrameModelSourceMemo<int,Program,std::pair<uint32_t,uint32_t>,Input,Geometry> memo;
  int asked=0,fetched=0,audited=0,stale=0;
  const auto provide_program=[&](uint32_t) { return Program(published); };
  const auto provide_geometry=[&](const NativeModelBatchLayout&,uint32_t) { return fixture.geometry; };
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t record) { return memo.ProgramFor(record,[&] { ++fetched; return provide_program(record); }); };
  sources.geometry=[&](const NativeModelBatchLayout& batch,uint32_t record) {
    return memo.GeometryFor({record,batch.address},Input{batch,record},[&] { ++fetched; return provide_geometry(batch,record); });
  };
  sources.generation=[&] {
    return memo.Validate([] { return 1; },[&](uint32_t record) { ++asked; return provide_program(record); },
      [&](const Input& input) { ++asked; return provide_geometry(input.first,input.second); },[](const auto& work) { work(); },
      [](const Program& held,const Program& now) { return NativeFullFrameModelSameProgram(held,now); });
  };
  sources.audit=[&](const NativeModelBatchLayout& batch,uint32_t record,const NativeFullFrameModelSourcePair& kept) {
    ++audited;
    stale+=!NativeFullFrameModelSameProgram(kept.first,provide_program(record)) || kept.second!=provide_geometry(batch,record);
  };
  NativeFullFrameModels models;
  const auto first=models.Build(snapshot,camera,pass,sources);
  Require(first.stats.sourced==3 && first.stats.derived==6 && fetched==3 && asked==0 && audited==0,
    "the first frame fetches one program and two geometries");
  for(int frame=0;frame<3;++frame) {
    const auto same=models.Build(snapshot,camera,pass,sources);
    Require(same.stats.sourced==0 && same.stats.reused==6 && fetched==3,"an unchanged frame re-sourced or fetched");
  }
  Require(asked==9 && audited==18 && !stale,"each unchanged frame validates three results and audits six kept draws");
  // Republished with only the camera moved (the guest pool holds the
  // render's camera, a pass-owned global the pass replaces): not a change.
  const auto generation=memo.generation();
  for(int frame=0;frame<3;++frame) {
    auto camera_only=std::make_shared<NativeSceneGroupMaterial>(*published);
    for(auto& constant:camera_only->constants)
      if(constant.name=="g_mViewProjection") constant.registers[frame*4]^=0x21;
    published=camera_only;
    const auto held=models.Build(snapshot,camera,pass,sources);
    Require(held.stats.sourced==0 && held.stats.reused==6 && held.stats.captures==0 && fetched==3 && !stale,
      "a program republished with only a pass-owned constant moved re-sourced or remade the draws");
  }
  Require(memo.generation()==generation && memo.stats().equivalents==3 && asked==18 && audited==36,
    "an equivalent program advanced the source generation");
  {
    // The equivalent program's frame is a fresh build's of the new program.
    NativeFullFrameModels fresh;
    NativeFullFrameModelSources direct;
    direct.program=[&](uint32_t record) { return provide_program(record); };
    direct.geometry=[&](const NativeModelBatchLayout& batch,uint32_t record) { return provide_geometry(batch,record); };
    const auto reason=SameModelFrame(models.Build(snapshot,camera,pass,sources),fresh.Build(snapshot,camera,pass,direct));
    Require(reason.empty(),"a frame over an equivalent held program differs from a fresh build of the new one");
    audited-=6; asked-=3;
  }
  // A constant value moved (a republished program, whoever wrote it).
  auto republished=std::make_shared<NativeSceneGroupMaterial>(*published);
  republished->constants[3].registers[7]^=0x10;
  published=republished;
  const auto moved=models.Build(snapshot,camera,pass,sources);
  Require(moved.stats.sourced==3 && moved.stats.captures==1 && moved.stats.derived==6 && fetched==3 && asked==21 && audited==36,
    "a moved constant re-sources every item from the validation's answers");
  const auto after=models.Build(snapshot,camera,pass,sources);
  Require(after.stats.sourced==0 && after.stats.reused==6 && audited==42 && !stale,"the new generation holds");
}
// A material whose native parameters are unpublished (its model resource was
// released: the material retired, "unpublished native material parameters")
// never costs the pass more than the items that draw it. The bridge's program
// provider returns null for it; a failure seen by the memo's validation (a
// change probe) is not a decline, one seen fetching a planned item is.
//  - The scenario runs: an object died and its model was released; the memo
//    still remembered its pass record, so the next validation probed it and
//    failed. Every live item still draws, nothing is marked, nothing declined.
//  - A planned item's record unpublished: that item alone is uncovered
//    (models_missing_program), the others draw; republished, it draws again.
void UnpublishedMaterial(std::shared_ptr<NativeRenderBackend> backend) {
  SkinnedFixture fixture(backend);
  const uint32_t kLive=0x3000,kReleased=0x3100;
  const auto live_layout=Layout(0x1000,true,3,{Mesh(0,true,false,{Batch(0x2000,{kLive})})});
  const auto released_layout=Layout(0x1100,true,3,{Mesh(0,true,false,{Batch(0x2200,{kReleased})})});
  std::vector<std::shared_ptr<NativeRenderEntry>> entries{Entry(1,{0,0,100},1,live_layout),Entry(2,{1,0,100},1,live_layout),
    Entry(3,{2,0,100},1,released_layout)};
  const auto snapshot_of=[&](size_t count) {
    NativeRenderRegistrySnapshot snapshot;
    for(size_t i=0;i<count;++i) snapshot.entries.push_back(entries[i]);
    return snapshot;
  };
  auto camera=MakeCamera();
  for(size_t i=0;i<16;++i) camera.pass.view_projection[i]=std::bit_cast<uint32_t>(i%5?0.f:1.5f);
  auto pass=fixture.Pass(); pass.census=true;
  auto published=std::make_shared<NativeSceneGroupMaterial>();
  published->program=fixture.program; published->constants=fixture.constants;
  using Program=std::shared_ptr<const NativeSceneGroupMaterial>;
  using Geometry=std::shared_ptr<const NativeIndexedMesh::RetainedDraw>;
  using Input=std::pair<NativeModelBatchLayout,uint32_t>;
  NativeFullFrameModelSourceMemo<int,Program,std::pair<uint32_t,uint32_t>,Input,Geometry> memo;
  std::set<uint32_t> unpublished;
  // The bridge's routing: a fetch's failure is reported as a decline, a
  // validation probe's is only noted.
  int declined=0,noted=0;
  const auto provide=[&](uint32_t record,int& failures) {
    if(unpublished.contains(record)) { ++failures; return Program(); }
    return Program(published);
  };
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t record) { return memo.ProgramFor(record,[&] { return provide(record,declined); }); };
  sources.geometry=[&](const NativeModelBatchLayout& batch,uint32_t record) {
    return memo.GeometryFor({record,batch.address},Input{batch,record},[&] { return fixture.geometry; });
  };
  sources.generation=[&] {
    return memo.Validate([] { return 1; },[&](uint32_t record) { return provide(record,noted); },
      [&](const Input&) { return fixture.geometry; },[](const auto& work) { work(); });
  };
  const auto uncovered=[](const NativeFullFrameModelFrame& frame) {
    return std::count_if(frame.census.begin(),frame.census.end(),[](const NativeCoverageMark& mark) {
      return mark.status==NativeCoverageStatus::Uncovered;
    });
  };
  NativeFullFrameModels models;
  const auto all=models.Build(snapshot_of(3),camera,pass,sources);
  Require(all.stats.drawn==3 && !uncovered(all),"three items, two materials, all drawn");
  // Object 3 dies and its model resource is released in the same step: the
  // registry no longer lists it, and its material is retired.
  unpublished.insert(kReleased);
  const auto generation=memo.generation();
  const auto died=models.Build(snapshot_of(2),camera,pass,sources);
  Require(memo.generation()!=generation && noted==1,"the validation probed the released record and advanced");
  Require(died.stats.drawn==2 && died.stats.missing_program==0 && !uncovered(died) && declined==0,
    "a released material no item draws declines nothing and drops nothing");
  const auto steady=models.Build(snapshot_of(2),camera,pass,sources);
  Require(steady.stats.drawn==2 && steady.stats.sourced==0 && noted==1,"the released record is forgotten after one probe");
  // A planned item's material unpublished: it alone is uncovered.
  NativeFullFrameModels planned;
  unpublished.clear();
  Require(planned.Build(snapshot_of(3),camera,pass,sources).stats.drawn==3,"republished: all drawn");
  unpublished.insert(kReleased);
  const auto one=planned.Build(snapshot_of(3),camera,pass,sources);
  Require(one.stats.drawn==2 && one.stats.missing_program==1 && uncovered(one)==1 && !one.batches.empty(),
    "one unpublished material drops only its item");
  const auto marked=std::find_if(one.census.begin(),one.census.end(),[](const NativeCoverageMark& mark) {
    return mark.status==NativeCoverageStatus::Uncovered;
  });
  Require(std::string_view(marked->reason)=="models_missing_program" && marked->vtable==kPlain.vtable,
    "the dropped item is counted by class with its reason");
  size_t instances=0;
  for(const auto& batch:one.batches) instances+=batch.snapshot.instances.size();
  Require(instances==2,"the other items' draws are recorded");
  unpublished.clear();
  const auto back=planned.Build(snapshot_of(3),camera,pass,sources);
  Require(back.stats.drawn==3 && !uncovered(back),"republished, the item draws again the next frame");
}
// A gameplay-like registry for the multi-frame checks and --models-bench:
// 1600 entries on a grid around the camera, of which about 150 pass
// visibility: skinned characters with three LOD models (a palette record and
// a bone-uploading record each), rigid props (one of whose programs reads the
// world animation), a mothership with instanced sphere worlds, and filed
// (mode 1) transparents. Every second frame is a registry publication: a new
// sources generation and animation, most skinned entries publish a new pose,
// some move (crossing LOD thresholds and the frustum), one disappears and one
// appears, and now and then a group material is republished with a moved
// constant. The camera moves every frame.
struct ModelsScene {
  using Constant=NativeSceneMaterialInputs::Constant;
  static constexpr uint32_t kEntries=1600,kBones=40,kSkinnedPasses=4,kRigidPasses=3;
  std::shared_ptr<NativeRenderBackend> backend;
  std::shared_ptr<NativeSceneMaterialProgram> skinned=std::make_shared<NativeSceneMaterialProgram>(),
    rigid=std::make_shared<NativeSceneMaterialProgram>(),water=std::make_shared<NativeSceneMaterialProgram>();
  std::vector<Constant> skinned_constants,rigid_constants,water_constants;
  std::map<uint32_t,std::shared_ptr<const NativeSceneGroupMaterial>> published;  // By pass record.
  std::vector<std::shared_ptr<const NativeIndexedMesh::RetainedDraw>> skinned_geometry,rigid_geometry;
  std::vector<std::array<std::shared_ptr<const NativeModelLayout>,3>> characters;  // Three kinds, three LODs.
  std::vector<std::shared_ptr<const NativeModelLayout>> props;
  std::shared_ptr<const NativeModelLayout> sphere;
  std::vector<std::shared_ptr<const NativeRenderEntry>> entries;
  NativeFullFrameModelCamera camera=MakeCamera();
  uint64_t generation=1;
  uint32_t next_object=0,frame=0;
  static std::vector<uint8_t> Floats(size_t count,float seed) {
    std::vector<uint8_t> bytes(count*4);
    for(size_t i=0;i<count;++i) SkinnedFixture::Word(bytes,i*4,std::bit_cast<uint32_t>(seed+float(i%37)*.125f));
    return bytes;
  }
  void Compile(NativeSceneMaterialProgram& program,const char* source,const char* name) {
    Effect effect; effect.source=source;
    program.backend=backend;
    program.vertex=program.reversed_vertex=CompileNativeShader(nullptr,effect,{false,"VS","vs_3_0"},name);
    program.pixel=CompileNativeShader(nullptr,effect,{true,"PS","ps_3_0"},name);
    NativeBackendTextureDesc texture; texture.width=texture.height=1; texture.format=DXGI_FORMAT_R8G8B8A8_UNORM;
    const uint8_t white[]{255,255,255,255};
    program.inputs.textures.push_back({"image"}); program.inputs.textures.push_back({"imageSampler"});
    program.textures={backend->CreateTexture(texture,white),{}};
  }
  std::shared_ptr<const NativeIndexedMesh::RetainedDraw> Geometry(const NativeSceneMaterialProgram& program,float scale) {
    std::vector<uint8_t> declaration(12),vertices(48),indices{0,0,0,1,0,2,0,0,0,2,0,3};
    SkinnedFixture::Word(declaration,4,0x2a23b9);
    const float points[]{-.125f*scale,-.25f,.5f, -.125f*scale,.25f,.5f, .125f*scale,.25f,.5f, .125f*scale,-.25f,.5f};
    for(size_t i=0;i<12;++i) SkinnedFixture::Word(vertices,i*4,std::bit_cast<uint32_t>(points[i]));
    NativeIndexedMesh mesh(*backend,program.vertex,declaration,12,vertices,indices,2);
    return std::make_shared<const NativeIndexedMesh::RetainedDraw>(mesh.RetainDraw(backend,0,6));
  }
  void Publish(uint32_t pass,const std::shared_ptr<NativeSceneMaterialProgram>& program,std::vector<Constant> constants) {
    auto group=std::make_shared<NativeSceneGroupMaterial>();
    group->group=pass; group->program=program; group->constants=std::move(constants);
    published[pass]=group;
  }
  explicit ModelsScene(std::shared_ptr<NativeRenderBackend> with):backend(std::move(with)) {
    // The palette shares $Globals with the world and camera matrices the
    // capture zeroes and a block of material parameters, as the game's do.
    Compile(*skinned,R"(
      float4x3 g_mWorldArray[68];
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float4 g_vParams[48];
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; int bone=int(abs(position.z*67))%68;
        float3 skinned=mul(float4(position,1),g_mWorldArray[bone]);
        o.position=mul(mul(float4(skinned,1),g_mWorld),g_mViewProjection);
        o.color=g_vParams[bone%48]; return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )","models-bench-skinned.fx");
    Compile(*rigid,R"(
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float4 g_vParams[16];
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; o.position=mul(mul(float4(position,1),g_mWorld),g_mViewProjection);
        o.color=g_vParams[int(abs(position.x*15))%16]; return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )","models-bench-rigid.fx");
    Compile(*water,R"(
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float4 m_WaterTime;
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; o.position=mul(mul(float4(position,1),g_mWorld),g_mViewProjection);
        o.color=m_WaterTime; return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )","models-bench-water.fx");
    const auto identity=SkinnedFixture::Floats({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1});
    skinned_constants={{false,"g_mWorldArray",std::vector<uint8_t>(68*48,0xcd),true},{false,"g_mWorld",identity,true},
      {false,"g_mViewProjection",identity,true},{false,"g_vParams",Floats(48*4,.5f),true},{true,"tint",Floats(4,1),false}};
    rigid_constants={{false,"g_mWorld",identity,true},{false,"g_mViewProjection",identity,true},
      {false,"g_vParams",Floats(16*4,.25f),true},{true,"tint",Floats(4,.75f),false}};
    water_constants={{false,"g_mWorld",identity,true},{false,"g_mViewProjection",identity,true},
      {false,"m_WaterTime",std::vector<uint8_t>(16),true},{true,"tint",Floats(4,.5f),false}};
    for(uint32_t p=0;p<kSkinnedPasses;++p) {
      auto constants=skinned_constants; constants[3].registers[p*4+1]^=uint8_t(p+1);
      Publish(0x3000+p*0x10,skinned,std::move(constants));
    }
    for(uint32_t p=0;p<kRigidPasses;++p) {
      auto constants=p==2?water_constants:rigid_constants; constants[p==2?3:2].registers[5]^=uint8_t(p+1);
      Publish(0x3800+p*0x10,p==2?water:rigid,std::move(constants));
    }
    for(uint32_t g=0;g<3;++g) { skinned_geometry.push_back(Geometry(*skinned,1+g*.5f)); rigid_geometry.push_back(Geometry(*rigid,1+g*.25f)); }
    // Characters: LOD 0 has a palette record and a bone record with two
    // passes, LODs 1 and 2 lose a pass each. Batches name their geometry by
    // address (Geometry(): address bits 4-5).
    for(uint32_t kind=0;kind<3;++kind) {
      std::array<std::shared_ptr<const NativeModelLayout>,3> lods;
      for(uint32_t lod=0;lod<3;++lod) {
        const uint32_t node=0x100000+kind*0x10000+lod*0x1000,a=0x3000+((kind+lod)%kSkinnedPasses)*0x10,b=0x3000+((kind+2)%kSkinnedPasses)*0x10;
        std::vector<NativeModelMeshLayout> meshes{Mesh(0,true,false,{Batch(node+0x10*((kind+lod)%3),{a})})};
        if(lod<2) meshes.push_back(Mesh(kind%kBones,false,true,{Batch(node+0x100+0x10*(kind%3),lod?std::vector<uint32_t>{b}:std::vector<uint32_t>{b,a})}));
        lods[lod]=Layout(node,true,kBones,std::move(meshes));
      }
      characters.push_back(lods);
    }
    for(uint32_t kind=0;kind<3;++kind)
      props.push_back(Layout(0x200000+kind*0x1000,false,2,{Mesh(0,false,true,{Batch(0x200000+kind*0x1000+0x10*kind,{0x3800u+kind*0x10})}),
        Mesh(1,false,true,{Batch(0x200800+kind*0x1000,{0x3800u+((kind+1)%kRigidPasses)*0x10})})}));
    auto layout=std::make_shared<NativeModelLayout>();
    layout->instance=0x9000; layout->node=0x300000; layout->single_world=true;
    layout->meshes={Mesh(0,false,true,{Batch(0x300010,{0x3800})}),Mesh(0,true,false,{})};
    sphere=layout;
    for(uint32_t i=0;i<kEntries;++i) entries.push_back(Spawn(i));
    camera.animation=NativeScenePassAnimation{0,0};
  }
  std::shared_ptr<const NativeRenderEntry> Spawn(uint32_t slot) {
    auto entry=std::make_shared<NativeRenderEntry>();
    entry->object=0x40000000u+slot*0x1000; entry->generation=++next_object;
    // A jittered grid, so rows do not cross LOD and cull depths together.
    const float x=float(int(slot%40)*20-390)+float(slot*37%17)*.9f,z=float(int(slot/40)*20-390)+float(slot*53%19)*.85f;
    entry->centre={x,0,z,1}; entry->radius=6; entry->cull_distance=280;
    const auto kind=slot%10;
    if(kind<7) {
      // A character: LOD thresholds 90 and 180.
      entry->type=&kCharacter; entry->lod_thresholds={90,180};
      for(const auto& lod:characters[slot%3]) entry->models.push_back({lod->instance,lod});
      entry->pose=AnimatedPose(slot,0);
      if(kind==6 && slot%3==0) { entry->mode=1; entry->sort_bias=float(1+slot%5); entry->cull_distance=1e6f; entry->radius=4; }
    } else {
      entry->type=&kPlain;
      const auto& prop=props[slot%3];
      entry->models.push_back({prop->instance,prop});
      entry->pose=AnimatedPose(slot,0,2);
      if(slot==47) {
        auto worlds=std::make_shared<std::vector<NativePoseMatrix>>(8,NativePoseMatrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1});
        for(size_t w=0;w<worlds->size();++w) (*worlds)[w][12]=float(w*3);
        entry->instanced.push_back({{sphere->instance,sphere},worlds});
      }
    }
    return entry;
  }
  static std::shared_ptr<const std::vector<NativePoseMatrix>> AnimatedPose(uint32_t slot,uint32_t step,uint32_t bones=kBones) {
    auto pose=std::make_shared<std::vector<NativePoseMatrix>>(bones);
    for(uint32_t b=0;b<bones;++b) {
      auto& m=(*pose)[b];
      m={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
      m[12]=float(slot%40)+float(b)*.5f; m[13]=float(step%64)*.03125f+float(b); m[14]=float(slot/40);
      m[1]=float((step+b)%9)*.01f;
    }
    return pose;
  }
  NativeFullFrameModelSources Sources() {
    NativeFullFrameModelSources sources;
    sources.program=[this](uint32_t pass) { const auto found=published.find(pass); return found==published.end()?nullptr:found->second; };
    sources.geometry=[this](const NativeModelBatchLayout& batch,uint32_t pass) {
      const auto& pool=pass>=0x3800?rigid_geometry:skinned_geometry;
      return pool[(batch.address>>4)%pool.size()];
    };
    sources.generation=[this] { return generation; };
    return sources;
  }
  NativeRenderRegistrySnapshot Snapshot() const {
    NativeRenderRegistrySnapshot snapshot;
    snapshot.generation=generation;
    for(const auto& entry:entries) snapshot.entries.push_back(entry);
    return snapshot;
  }
  // The next frame's inputs. Every second frame publishes.
  void Step() {
    ++frame;
    auto& view=camera.visibility.matrix;
    view[12]=std::sin(float(frame)*.05f)*30; view[14]=std::cos(float(frame)*.03f)*25;
    for(size_t i=0;i<16;++i) camera.pass.view_projection[i]=std::bit_cast<uint32_t>(i%5?float(i)*.001f*float(frame%7):1.f+float(frame)*.01f);
    camera.pass.view=camera.pass.view_projection;
    if(frame%2) return;
    ++generation;
    const auto tick=frame/2;
    camera.animation=NativeScenePassAnimation{tick,tick/3};
    for(uint32_t slot=0;slot<entries.size();++slot) {
      const bool animated=entries[slot]->type==&kCharacter && (slot*7+tick)%10<7;
      const bool moved=(slot*13+tick*29)%97==0;
      if(!animated && !moved) continue;
      auto entry=std::make_shared<NativeRenderEntry>(*entries[slot]);
      if(animated) entry->pose=AnimatedPose(slot,tick);
      if(moved) { entry->centre[2]+=float(int(tick%5)-2)*40; entry->centre[0]+=float(int(tick%3)-1)*15; }
      entries[slot]=entry;
    }
    // One entry dies and its slot is reborn as a new object (a new generation).
    const auto dead=(tick*131)%entries.size();
    entries[dead]=Spawn(uint32_t(dead));
    // A disappearing entry: hidden for one publication, then shown again.
    for(const auto [slot,hide]:{std::pair{((tick-1)*71)%entries.size(),false},std::pair{(tick*71)%entries.size(),true}}) {
      auto toggled=std::make_shared<NativeRenderEntry>(*entries[slot]); toggled->hidden=hide; entries[slot]=toggled;
    }
    // Now and then a group material republishes with a moved constant (and,
    // at other times, with equal constants: a new object, the same values).
    if(tick%8==3) {
      auto group=std::make_shared<NativeSceneGroupMaterial>(*published[0x3000+(tick%kSkinnedPasses)*0x10]);
      group->constants[3].registers[9]=uint8_t(tick); published[group->group]=group;
    }
    if(tick%8==6) published[0x3810]=std::make_shared<NativeSceneGroupMaterial>(*published[0x3810]);
  }
  NativeFullFrameModelPass Pass() const {
    NativeFullFrameModelPass pass;
    pass.targets.rtv_format[0]=DXGI_FORMAT_R8G8B8A8_UNORM; pass.targets.dsv_format=DXGI_FORMAT_D32_FLOAT;
    pass.viewport={0,0,1280,720,0,1}; pass.scissor={0,0,1280,720};
    return pass;
  }
};
// Whether two builds of the same inputs made the same frame: the same plan,
// the same batches (view bit for bit, transparency, key, filing order) with
// the same draws in the same order: geometry, pipeline, an equivalent material
// (every constant byte, texture, sampler and blend factor), world and previous
// bit for bit, and the same material sharing between neighbours (what the
// renderer instances). Instance ids are lifetime tokens and not compared.
std::string SameModelFrame(const NativeFullFrameModelFrame& a,const NativeFullFrameModelFrame& b) {
  const auto same_bits=[](const auto& x,const auto& y) { return !std::memcmp(&x,&y,sizeof(x)); };
  const auto same_items=[&](const std::vector<NativeFullFrameModelItem>& x,const std::vector<NativeFullFrameModelItem>& y) {
    if(x.size()!=y.size()) return false;
    for(size_t i=0;i<x.size();++i)
      if(x[i].entry!=y[i].entry || x[i].model!=y[i].model || !same_bits(x[i].depth,y[i].depth) || !same_bits(x[i].view_z,y[i].view_z) ||
         x[i].key!=y[i].key || x[i].transparent!=y[i].transparent || x[i].instanced!=y[i].instanced || x[i].world!=y[i].world) return false;
    return true;
  };
  if(!same_items(a.plan.opaque,b.plan.opaque) || !same_items(a.plan.transparent,b.plan.transparent)) return "plan";
  if(a.stats.items!=b.stats.items || a.stats.drawn!=b.stats.drawn || a.stats.draws!=b.stats.draws) return "draw counts";
  if(a.batches.size()!=b.batches.size()) return "batch count";
  for(size_t i=0;i<a.batches.size();++i) {
    const auto& x=a.batches[i]; const auto& y=b.batches[i];
    if(x.transparent!=y.transparent || x.key!=y.key || x.order!=y.order || x.snapshot.tick!=y.snapshot.tick) return "batch route";
    if(!NativeSceneCameraIdentical(x.view,y.view) || !same_bits(x.view.viewport,y.view.viewport) ||
       !same_bits(x.view.scissor,y.view.scissor) || x.view.scissor_enabled!=y.view.scissor_enabled) return "batch view";
    if(x.snapshot.instances.size()!=y.snapshot.instances.size()) return "batch draw count";
    for(size_t d=0;d<x.snapshot.instances.size();++d) {
      const auto& p=*x.snapshot.instances[d]; const auto& q=*y.snapshot.instances[d];
      if(p.object.geometry!=q.object.geometry || !p.object.material || !q.object.material ||
         p.object.material->pipeline()!=q.object.material->pipeline() || !p.object.material->Equivalent(*q.object.material)) return "draw material";
      if(!same_bits(p.object.world,q.object.world) || !same_bits(p.previous,q.previous) || p.changed_tick!=q.changed_tick ||
         p.object.visible!=q.object.visible || p.object.order!=q.object.order || p.object.bounds!=q.object.bounds) return "draw world";
      if(d && (x.snapshot.instances[d-1]->object.material==p.object.material)!=(y.snapshot.instances[d-1]->object.material==q.object.material))
        return "material sharing";
    }
  }
  return {};
}
bool models_bench=false;
// NativeFullFrameModels across gameplay-like frames (ModelsScene): every
// frame of one persistent instance equals a fresh instance's build of the
// same inputs, through moves, LOD changes, appearing and disappearing
// entries, camera moves, new poses, new generations and republished
// materials. With --models-bench it runs 600 frames, checks every 50th and
// prints the persistent build's mean and worst per-frame times.
void ModelFrames(std::shared_ptr<NativeRenderBackend> backend) {
  ModelsScene scene(backend);
  const auto sources=scene.Sources();
  auto pass=scene.Pass();
  NativeFullFrameModels models;
  const bool bench=models_bench;
  const uint32_t frames=bench?600:40;
  double total_ms=0,publication_ms=0,worst_ms=0;
  std::array<double,3> stages_ms{};  // Visibility, programs, resolve.
  uint64_t draws=0,items=0,publications=0;
  NativeFullFrameModelFrame::Stats totals{};
  for(uint32_t frame=0;frame<frames;++frame) {
    scene.Step();
    // Pass inputs move too, for a while: the filtering (every row resolves
    // again) and the palette clamp (every skinned constant set is repacked).
    // Not in the bench, which measures gameplay.
    const bool filtered=!bench && frame>=17 && frame<21,clamped=!bench && frame>=25 && frame<31;
    const bool pass_moved=filtered!=(pass.filtering==4) || clamped!=(pass.palette_limit==32);
    pass.filtering=filtered?4:-1;
    pass.palette_limit=clamped?32:kNativeBonePaletteShaderBones;
    const auto snapshot=scene.Snapshot();
    // Build's stages as the host times them (frame.native.models.*).
    std::array<double,3> stage{};
    auto mark=std::chrono::steady_clock::now();
    int current=-1;
    const auto timed=[&](NativeFullFrameModelPhase next) {
      const auto now=std::chrono::steady_clock::now();
      if(current>=0) stage[size_t(current)]+=std::chrono::duration<double,std::milli>(now-mark).count();
      mark=now; current=next==NativeFullFrameModelPhase::Done?-1:int(next);
    };
    const auto t0=std::chrono::steady_clock::now();
    const auto built=models.Build(snapshot,scene.camera,pass,sources,timed);
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    if(frame>=4) {
      for(size_t i=0;i<stage.size();++i) stages_ms[i]+=stage[i];
      total_ms+=ms; worst_ms=(std::max)(worst_ms,ms);
      if(scene.frame%2==0) { publication_ms+=ms; ++publications; }
    }
    const auto& s=built.stats;
    draws+=s.draws; items+=s.items;
    totals.resolves+=s.resolves; totals.captures+=s.captures; totals.palettes+=s.palettes; totals.cache_hits+=s.cache_hits;
    totals.reused+=s.reused; totals.derived+=s.derived; totals.sourced+=s.sourced; totals.programs+=s.programs;
    totals.geometries+=s.geometries; totals.rows+=s.rows; totals.camera_rows+=s.camera_rows;
    Require(s.failed==0 && s.missing_program==0 && s.missing_geometry==0 && s.palette==0,"a models bench draw failed");
    Require(built.plan.opaque.size()>80 && s.draws>100 && !built.plan.transparent.empty(),"the models bench scene drew too little");
    Require(s.reused+s.derived==s.draws,"every drawn object is carried or made");
    if(frame>=2 && !pass_moved) {
      if(scene.frame%2) {
        // Between publications only the camera moved: only items the moved
        // camera brought into view or to another LOD are gathered (the
        // providers asked only for batch values new this generation), almost
        // every object is carried and every row takes the camera in place.
        Require(s.sourced*8<=s.items && (s.sourced || (s.programs==0 && s.geometries==0)) && s.reused*10>=s.draws*9 &&
          s.camera_rows==s.rows,
          "a camera-only models frame rebuilt what did not move");
      } else {
        // A publication: every item is gathered again at the new generation,
        // the providers answer once per pass record and batch value, and the
        // carried objects are those of entries whose poses did not move.
        Require(s.sourced==s.items && s.programs<=ModelsScene::kSkinnedPasses+ModelsScene::kRigidPasses &&
          s.geometries<=24 && s.reused*5>=s.draws,"a publication frame rebuilt what did not move");
      }
    }
    if(bench && frame%50) continue;
    NativeFullFrameModels fresh;
    const auto reason=SameModelFrame(built,fresh.Build(snapshot,scene.camera,pass,sources));
    if(!reason.empty()) throw std::runtime_error("a persistent models frame differs from a fresh build: "+reason+" (frame "+std::to_string(frame)+")");
  }
  if(bench) {
    const auto measured=double(frames-4);
    std::cout<<"models frames: build_ms="<<total_ms/measured<<" publication_ms="<<publication_ms/double(publications)
      <<" other_ms="<<(total_ms-publication_ms)/(measured-double(publications))<<" worst_ms="<<worst_ms
      <<" visibility_ms="<<stages_ms[0]/measured<<" programs_ms="<<stages_ms[1]/measured<<" resolve_ms="<<stages_ms[2]/measured
      <<" items="<<items/frames<<" draws="<<draws/frames<<" resolves="<<double(totals.resolves)/frames
      <<" captures="<<double(totals.captures)/frames<<" palettes="<<double(totals.palettes)/frames
      <<" cache_hits="<<double(totals.cache_hits)/frames<<" reused="<<double(totals.reused)/frames
      <<" derived="<<double(totals.derived)/frames<<" sourced="<<double(totals.sourced)/frames
      <<" programs="<<double(totals.programs)/frames<<" geometries="<<double(totals.geometries)/frames
      <<" rows="<<double(totals.rows)/frames<<" camera_rows="<<double(totals.camera_rows)/frames<<"\n";
  }
}
// The UFO swarm mission (M212) as the models pass sees it, for the multi-frame
// checks and --models-bench: 1700 entries, of which 172 are drawn: 66 UFOs
// (three rigid records each, 198 draws whose material reads g_Highlight and
// g_Time; each UFO stores both every tick, g_Time a new value every tick),
// 50 skinned soldiers (a palette record and a bone record) and 56 static
// props. The UFOs and 48 soldiers move every tick (114 moving items), and
// every tick renders twice with pose interpolation (a tick frame, then a
// render-only frame). The sources are wired as the bridge wires them: a
// NativeFullFrameModelSourceMemo over providers that republish every group
// material each render with the camera the guest pool now holds (the
// published g_mViewProjection: a pass-owned constant the pass replaces; the
// game's source generation advanced at almost every render), and materials
// interned as the adapter interns them. One prop material's own constants
// move every tick, and one UFO material's every fourth tick.
struct UfoScene {
  using Constant=NativeSceneMaterialInputs::Constant;
  using Program=std::shared_ptr<const NativeSceneGroupMaterial>;
  using Geometry=std::shared_ptr<const NativeIndexedMesh::RetainedDraw>;
  using Input=std::pair<NativeModelBatchLayout,uint32_t>;
  static constexpr uint32_t kUfos=66,kSoldiers=50,kProps=56,kHidden=1528,kUfoPasses=12,kPropPasses=8,kSkinnedPasses=7,kBones=24;
  std::shared_ptr<NativeRenderBackend> backend;
  std::shared_ptr<NativeSceneMaterialProgram> ufo=std::make_shared<NativeSceneMaterialProgram>(),
    rigid=std::make_shared<NativeSceneMaterialProgram>(),skinned=std::make_shared<NativeSceneMaterialProgram>();
  std::map<uint32_t,Program> published;
  std::array<std::vector<Geometry>,3> geometry;  // Skinned, UFO, prop programs.
  std::array<std::shared_ptr<const NativeModelLayout>,3> ufos;
  std::array<std::shared_ptr<const NativeModelLayout>,2> soldiers;
  std::vector<std::shared_ptr<const NativeModelLayout>> props;
  std::vector<std::shared_ptr<const NativeRenderEntry>> entries;
  NativeFullFrameModelCamera camera=MakeCamera();
  uint64_t tick=1;
  uint32_t frame=0;
  bool tick_frame=true;
  float fraction=1;
  std::map<uint64_t,std::vector<std::shared_ptr<const NativeSceneMaterial>>> interned;
  NativeFullFrameModelSourceMemo<int,Program,std::pair<uint32_t,uint32_t>,Input,Geometry> memo;
  void Compile(NativeSceneMaterialProgram& program,const char* source,const char* name) {
    Effect effect; effect.source=source;
    program.backend=backend;
    program.vertex=program.reversed_vertex=CompileNativeShader(nullptr,effect,{false,"VS","vs_3_0"},name);
    program.pixel=CompileNativeShader(nullptr,effect,{true,"PS","ps_3_0"},name);
    NativeBackendTextureDesc texture; texture.width=texture.height=1; texture.format=DXGI_FORMAT_R8G8B8A8_UNORM;
    const uint8_t white[]{255,255,255,255};
    program.inputs.textures.push_back({"image"}); program.inputs.textures.push_back({"imageSampler"});
    program.textures={backend->CreateTexture(texture,white),{}};
  }
  Geometry MakeGeometry(const NativeSceneMaterialProgram& program,float scale) {
    std::vector<uint8_t> declaration(12),vertices(48),indices{0,0,0,1,0,2,0,0,0,2,0,3};
    SkinnedFixture::Word(declaration,4,0x2a23b9);
    const float points[]{-.125f*scale,-.25f,.5f, -.125f*scale,.25f,.5f, .125f*scale,.25f,.5f, .125f*scale,-.25f,.5f};
    for(size_t i=0;i<12;++i) SkinnedFixture::Word(vertices,i*4,std::bit_cast<uint32_t>(points[i]));
    NativeIndexedMesh mesh(*backend,program.vertex,declaration,12,vertices,indices,2);
    return std::make_shared<const NativeIndexedMesh::RetainedDraw>(mesh.RetainDraw(backend,0,6));
  }
  static std::vector<uint8_t> Matrix(const std::array<uint32_t,16>& words) {
    std::vector<uint8_t> bytes(64);
    for(size_t i=0;i<16;++i) SkinnedFixture::Word(bytes,i*4,words[i]);
    return bytes;
  }
  // Every group material republished with the camera the guest pool holds
  // now: a new object whose only moved bytes are a pass-owned constant's.
  void Republish() {
    for(auto& [pass,group]:published) {
      auto next=std::make_shared<NativeSceneGroupMaterial>(*group);
      for(auto& constant:next->constants) if(constant.name=="g_mViewProjection") constant.registers=Matrix(camera.pass.view_projection);
      group=next;
    }
  }
  explicit UfoScene(std::shared_ptr<NativeRenderBackend> with):backend(std::move(with)) {
    Compile(*ufo,R"(
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float4 g_Highlight;
      float4 g_Time;
      float4 g_vParams[24];
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; o.position=mul(mul(float4(position,1),g_mWorld),g_mViewProjection);
        o.color=g_Highlight+g_Time.xxxx*g_vParams[int(abs(position.x*23))%24]; return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )","ufo-bench-ufo.fx");
    Compile(*rigid,R"(
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float4 g_vParams[16];
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; o.position=mul(mul(float4(position,1),g_mWorld),g_mViewProjection);
        o.color=g_vParams[int(abs(position.x*15))%16]; return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )","ufo-bench-rigid.fx");
    Compile(*skinned,R"(
      float4x3 g_mWorldArray[68];
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float4 g_vParams[48];
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0) {
        V o; int bone=int(abs(position.z*67))%68;
        float3 skinned=mul(float4(position,1),g_mWorldArray[bone]);
        o.position=mul(mul(float4(skinned,1),g_mWorld),g_mViewProjection);
        o.color=g_vParams[bone%48]; return o;
      }
      float4 tint;
      Texture2D image; SamplerState imageSampler;
      float4 PS(V v):SV_Target { return v.color*tint*image.Sample(imageSampler,float2(.5,.5)); }
    )","ufo-bench-skinned.fx");
    const auto identity=SkinnedFixture::Floats({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1});
    const auto publish=[&](uint32_t pass,const std::shared_ptr<NativeSceneMaterialProgram>& program,std::vector<Constant> constants) {
      auto group=std::make_shared<NativeSceneGroupMaterial>();
      group->group=pass; group->program=program; group->constants=std::move(constants);
      published[pass]=group;
    };
    for(uint32_t p=0;p<kUfoPasses;++p)
      publish(0x3800+p*0x10,ufo,{{false,"g_mWorld",identity,true},{false,"g_mViewProjection",identity,true},
        {false,"g_Highlight",ModelsScene::Floats(4,0),true},{false,"g_Time",ModelsScene::Floats(4,3),true},
        {false,"g_vParams",ModelsScene::Floats(24*4,.25f+float(p)*.5f),true},{true,"tint",ModelsScene::Floats(4,.75f),false}});
    for(uint32_t p=0;p<kPropPasses;++p)
      publish(0x3900+p*0x10,rigid,{{false,"g_mWorld",identity,true},{false,"g_mViewProjection",identity,true},
        {false,"g_vParams",ModelsScene::Floats(16*4,.125f+float(p)),true},{true,"tint",ModelsScene::Floats(4,.5f),false}});
    for(uint32_t p=0;p<kSkinnedPasses;++p)
      publish(0x3000+p*0x10,skinned,{{false,"g_mWorldArray",std::vector<uint8_t>(68*48,0xcd),true},{false,"g_mWorld",identity,true},
        {false,"g_mViewProjection",identity,true},{false,"g_vParams",ModelsScene::Floats(48*4,.5f+float(p)),true},
        {true,"tint",ModelsScene::Floats(4,1),false}});
    for(uint32_t g=0;g<3;++g) {
      geometry[0].push_back(MakeGeometry(*skinned,1+g*.5f));
      geometry[1].push_back(MakeGeometry(*ufo,1+g*.25f));
      geometry[2].push_back(MakeGeometry(*rigid,1+g*.125f));
    }
    // A UFO kind: three records on three bones, each its own material.
    for(uint32_t kind=0;kind<3;++kind) {
      const uint32_t node=0x200000+kind*0x1000;
      std::vector<NativeModelMeshLayout> meshes;
      for(uint32_t m=0;m<3;++m) meshes.push_back(Mesh(m,false,true,{Batch(node+0x10*((kind+m)%3),{0x3800u+((kind*4+m)%kUfoPasses)*0x10})}));
      ufos[kind]=Layout(node,false,3,std::move(meshes));
    }
    for(uint32_t kind=0;kind<2;++kind) {
      const uint32_t node=0x100000+kind*0x1000;
      soldiers[kind]=Layout(node,true,kBones,{Mesh(0,true,false,{Batch(node+0x10*kind,{0x3000u+(kind*3%kSkinnedPasses)*0x10})}),
        Mesh(kind+1,false,true,{Batch(node+0x100+0x10*(kind+1),{0x3000u+((kind*3+2)%kSkinnedPasses)*0x10})})});
    }
    for(uint32_t kind=0;kind<kPropPasses;++kind) {
      const uint32_t node=0x300000+kind*0x1000;
      props.push_back(Layout(node,false,1,{Mesh(0,false,true,{Batch(node+0x10*(kind%3),{0x3900u+kind*0x10})})}));
    }
    for(uint32_t slot=0;slot<kUfos+kSoldiers+kProps+kHidden;++slot) entries.push_back(Spawn(slot));
    Republish();
  }
  // Drawn entries in front of the camera (z 60..240, inside the side planes),
  // the rest behind it (frustum culled).
  std::shared_ptr<NativeRenderEntry> Spawn(uint32_t slot) {
    auto entry=std::make_shared<NativeRenderEntry>();
    entry->object=0x40000000u+slot*0x1000; entry->generation=slot+1;
    const float z=60+float(slot*37%181),x=(float(slot*53%101)-50)*z/120,y=float(slot*29%41)-20;
    entry->centre={x,y,slot<kUfos+kSoldiers+kProps?z:-z,1}; entry->radius=4; entry->cull_distance=1e5f;
    entry->type=&kPlain;
    if(slot<kUfos) {
      const auto& layout=ufos[slot%3];
      entry->models.push_back({layout->instance,layout});
      entry->pose=UfoPose(slot,tick);
      entry->constants=UfoConstants(slot,tick);
    } else if(slot<kUfos+kSoldiers) {
      entry->type=&kCharacter;
      const auto& layout=soldiers[slot%2];
      entry->models.push_back({layout->instance,layout});
      entry->pose=MovingPose(slot,tick,kBones);
    } else {
      const auto& layout=props[slot%kPropPasses];
      entry->models.push_back({layout->instance,layout});
      entry->pose=Pose(1);
    }
    return entry;
  }
  // Rigid bones (a rotation about y and a translation) that move a little
  // every tick, so an interpolated render draws them between two ticks.
  static std::shared_ptr<const std::vector<NativePoseMatrix>> MovingPose(uint32_t slot,uint64_t at,uint32_t bones) {
    auto pose=std::make_shared<std::vector<NativePoseMatrix>>(bones);
    for(uint32_t b=0;b<bones;++b) {
      const float t=float(at)*.05f+float(slot)+float(b)*.3f,c=std::cos(t),s=std::sin(t);
      (*pose)[b]={c,0,-s,0, 0,1,0,0, s,0,c,0, std::sin(t)*4+float(b),std::cos(t*.7f)*2,float(slot%7)+float(b)*.5f,1};
    }
    return pose;
  }
  static std::shared_ptr<const std::vector<NativePoseMatrix>> UfoPose(uint32_t slot,uint64_t at) { return MovingPose(slot,at,3); }
  // g_Highlight flashes now and then (a hit); g_Time moves every tick.
  static NativeRenderConstants UfoConstants(uint32_t slot,uint64_t at) {
    const float highlight=(slot+at/4)%9==0?1.f:0.f;
    return ObjectConstants({ObjectConstant("g_Highlight",{highlight,0,0,1}),
      ObjectConstant("g_Time",{float(at)*(1.f/60)+float(slot)*.1f,0,0,1})});
  }
  // The next render: the camera moves and the group materials republish
  // every render; every second render is a new tick (its first render),
  // which moves the UFOs and most soldiers, each blending from its last pose.
  void Step() {
    ++frame;
    tick_frame=frame%2==1;
    fraction=tick_frame?.35f:.85f;
    auto& view=camera.visibility.matrix;
    view[12]=std::sin(float(frame)*.02f)*3; view[13]=std::cos(float(frame)*.03f)*2;
    for(size_t i=0;i<16;++i) camera.pass.view_projection[i]=std::bit_cast<uint32_t>(i%5?float(i)*.001f*float(frame%11):1.f+float(frame)*.001f);
    camera.pass.view=camera.pass.view_projection;
    Republish();
    if(!tick_frame) return;
    ++tick;
    // Materials whose own constants move every tick (a prop's) and every
    // fourth tick (a UFO material's: its rows' per-object materials are made
    // against the new capture).
    const auto moved=[&](uint32_t pass) {
      auto next=std::make_shared<NativeSceneGroupMaterial>(*published[pass]);
      for(auto& constant:next->constants) if(constant.name=="g_vParams") constant.registers[3]=uint8_t(tick);
      published[pass]=next;
    };
    moved(0x3970);
    if(tick%4==0) moved(0x3810);
    for(uint32_t slot=0;slot<kUfos+kSoldiers;++slot) {
      if(slot>=kUfos+kSoldiers-2) continue;  // Two soldiers stand still.
      auto entry=std::make_shared<NativeRenderEntry>(*entries[slot]);
      entry->motion={entry->pose,tick,false};
      if(slot<kUfos) { entry->pose=UfoPose(slot,tick); entry->constants=UfoConstants(slot,tick); }
      else entry->pose=MovingPose(slot,tick,kBones);
      entries[slot]=entry;
    }
  }
  NativeRenderRegistrySnapshot Snapshot() const {
    NativeRenderRegistrySnapshot snapshot;
    snapshot.generation=tick;
    for(const auto& entry:entries) snapshot.entries.push_back(entry);
    return snapshot;
  }
  NativeFullFrameModelPass Pass() const {
    NativeFullFrameModelPass pass;
    pass.targets.rtv_format[0]=DXGI_FORMAT_R8G8B8A8_UNORM; pass.targets.dsv_format=DXGI_FORMAT_D32_FLOAT;
    pass.viewport={0,0,1280,720,0,1}; pass.scissor={0,0,1280,720};
    pass.motion={tick,fraction,1,true,true};
    pass.tick_frame=tick_frame;
    return pass;
  }
  Program Provide(uint32_t pass) const { const auto found=published.find(pass); return found==published.end()?nullptr:found->second; }
  Geometry ProvideGeometry(const NativeModelBatchLayout& batch,uint32_t pass) const {
    const auto& pool=geometry[pass>=0x3900?2:pass>=0x3800?1:0];
    return pool[(batch.address>>4)%pool.size()];
  }
  // The adapter's intern: one object per equivalent material.
  std::shared_ptr<const NativeSceneMaterial> Intern(std::shared_ptr<const NativeSceneMaterial> material) {
    auto& bucket=interned[material->fingerprint()];
    for(const auto& known:bucket) if(known->pipeline()==material->pipeline() && known->Equivalent(*material)) return known;
    bucket.push_back(material);
    return material;
  }
  // As the bridge wires them: the memo in front of the providers and its change signal.
  NativeFullFrameModelSources Sources() {
    NativeFullFrameModelSources sources;
    sources.program=[this](uint32_t record) { return memo.ProgramFor(record,[&] { return Provide(record); }); };
    sources.geometry=[this](const NativeModelBatchLayout& batch,uint32_t record) {
      return memo.GeometryFor({record,batch.address},Input{batch,record},[&] { return ProvideGeometry(batch,record); });
    };
    sources.intern=[this](std::shared_ptr<const NativeSceneMaterial> material) { return Intern(std::move(material)); };
    sources.exclusive=[](const std::function<void()>& work) { work(); };
    sources.generation=[this] {
      return memo.Validate([] { return 1; },[&](uint32_t record) { return Provide(record); },
        [&](const Input& input) { return ProvideGeometry(input.first,input.second); },[](const auto& work) { work(); },
        [](const Program& held,const Program& now) { return NativeFullFrameModelSameProgram(held,now); });
    };
    return sources;
  }
  // The reuse-off wiring: the providers directly, no change signal.
  NativeFullFrameModelSources Direct() {
    NativeFullFrameModelSources sources;
    sources.program=[this](uint32_t record) { return Provide(record); };
    sources.geometry=[this](const NativeModelBatchLayout& batch,uint32_t record) { return ProvideGeometry(batch,record); };
    sources.intern=[this](std::shared_ptr<const NativeSceneMaterial> material) { return Intern(std::move(material)); };
    sources.exclusive=[](const std::function<void()>& work) { work(); };
    return sources;
  }
};
// NativeFullFrameModels over the UFO swarm (UfoScene) against a reuse-off
// instance (every draw captured in full from the providers' fresh answers,
// per-object constants included) built from the same inputs every render:
// every checked frame is the same frame. With --models-bench it runs 600
// renders, checks every 50th and prints the persistent build's timings.
void UfoFrames(std::shared_ptr<NativeRenderBackend> backend) {
  UfoScene scene(backend);
  const auto sources=scene.Sources(),direct=scene.Direct();
  NativeFullFrameModels models,reference;
  const bool bench=models_bench;
  const uint32_t frames=bench?600:24;
  double total_ms=0,tick_ms=0,worst_ms=0;
  std::array<double,3> stages_ms{};
  uint64_t measured=0,ticks=0;
  NativeFullFrameModelFrame::Stats totals{};
  for(uint32_t frame=0;frame<frames;++frame) {
    scene.Step();
    const auto pass=scene.Pass();
    const auto snapshot=scene.Snapshot();
    std::array<double,3> stage{};
    auto mark=std::chrono::steady_clock::now();
    int current=-1;
    const auto timed=[&](NativeFullFrameModelPhase next) {
      const auto now=std::chrono::steady_clock::now();
      if(current>=0) stage[size_t(current)]+=std::chrono::duration<double,std::milli>(now-mark).count();
      mark=now; current=next==NativeFullFrameModelPhase::Done?-1:int(next);
    };
    const auto t0=std::chrono::steady_clock::now();
    const auto built=models.Build(snapshot,scene.camera,pass,sources,timed);
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    NativeFullFrameModelFrame full;
    {
      const NativeReuseOffLatch latch(true);
      full=reference.Build(snapshot,scene.camera,pass,direct);
    }
    const auto& s=built.stats;
    Require(s.failed==0 && s.missing_program==0 && s.missing_geometry==0 && s.palette==0,"a UFO frame draw failed");
    Require(s.items==UfoScene::kUfos+UfoScene::kSoldiers+UfoScene::kProps && s.drawn==s.items && s.draws==354,
      "the UFO scene draws every item in front of the camera");
    Require(frame<1 || s.blended==UfoScene::kUfos+UfoScene::kSoldiers-2,"the moving items blend");
    Require(s.reused+s.derived==s.draws,"every drawn object is carried or made");
    Require(s.object_captures==0,"a UFO draw captured its object constants in full");
    if(frame>=2) {
      // A render-only frame: the camera and the published camera moved, and
      // the blends; nothing is re-sourced and no per-object value moved (the
      // moving UFOs' objects take their kept materials with new worlds). A
      // tick: every UFO's g_Time moved (one patch per UFO record), and the
      // materials whose own constants moved are captured again.
      if(!scene.tick_frame)
        Require(s.sourced==0 && s.object_constants==UfoScene::kUfos*3 && s.object_patches==0 && s.captures==0 &&
          s.camera_rows==s.rows,"a render-only UFO frame re-sourced or remade what did not move");
      else
        Require(s.object_constants==UfoScene::kUfos*3 && s.object_patches==UfoScene::kUfos*3 && s.captures>=1 && s.captures<=2,
          "a UFO tick frame");
      // The static props (bar the moved material's) carry their objects.
      Require(s.reused>=40,"the static props were remade");
    }
    if(frame>=4) {
      for(size_t i=0;i<stage.size();++i) stages_ms[i]+=stage[i];
      total_ms+=ms; worst_ms=(std::max)(worst_ms,ms); ++measured;
      if(scene.tick_frame) { tick_ms+=ms; ++ticks; }
      totals.reused+=s.reused; totals.derived+=s.derived; totals.sourced+=s.sourced; totals.object_constants+=s.object_constants;
      totals.captures+=s.captures; totals.palettes+=s.palettes; totals.resolves+=s.resolves; totals.rows+=s.rows;
      totals.camera_rows+=s.camera_rows; totals.blended+=s.blended; totals.memo_hits+=s.memo_hits;
      totals.object_patches+=s.object_patches; totals.object_captures+=s.object_captures;
    }
    if(bench && frame%50) continue;
    const auto reason=SameModelFrame(built,full);
    if(!reason.empty()) throw std::runtime_error("a UFO models frame differs from the full-capture build: "+reason+" (frame "+std::to_string(frame)+")");
  }
  if(bench) {
    const auto n=double(measured);
    std::cout<<"ufo frames: build_ms="<<total_ms/n<<" tick_ms="<<tick_ms/double(ticks)<<" render_only_ms="<<(total_ms-tick_ms)/(n-double(ticks))
      <<" worst_ms="<<worst_ms<<" visibility_ms="<<stages_ms[0]/n<<" programs_ms="<<stages_ms[1]/n<<" resolve_ms="<<stages_ms[2]/n
      <<" reused="<<double(totals.reused)/n<<" derived="<<double(totals.derived)/n<<" sourced="<<double(totals.sourced)/n
      <<" object_constants="<<double(totals.object_constants)/n<<" object_patches="<<double(totals.object_patches)/n
      <<" object_captures="<<double(totals.object_captures)/n<<" captures="<<double(totals.captures)/n
      <<" palettes="<<double(totals.palettes)/n<<" rows="<<double(totals.rows)/n<<" camera_rows="<<double(totals.camera_rows)/n
      <<" blended="<<double(totals.blended)/n<<" source_advances="<<scene.memo.stats().advances
      <<" source_equivalents="<<scene.memo.stats().equivalents<<"\n";
  }
}
// edf_native_reuse_off (native_reuse.h) across gameplay-like frames with pose
// interpolation: one instance with reuse on, one with every frame's reuse off
// and one alternating (off on even frames, as edf_native_reuse_off_alternate=1
// runs it) build the same inputs; every frame of all three is the same frame.
// Reuse-off frames carry, reuse and memoize nothing (no carried object, cache
// hit, side-table hit or pose-blend reuse), and an alternating instance's
// reuse-on frames, built on state its reuse-off frames rebuilt, still match.
void ReuseOffFrames(std::shared_ptr<NativeRenderBackend> backend) {
  ModelsScene scene(backend);
  const auto sources=scene.Sources();
  auto pass=scene.Pass();
  NativeFullFrameModels on,off,alternating;
  // Each pose object's motion, made when it is first seen: the object's last
  // pose and the tick that published it, so it blends over its tick's frames.
  std::map<const void*,std::pair<NativeRenderPose,NativeRenderPoseMotion>> motions;  // Holds the pose: no address reuse.
  std::map<uint32_t,NativeRenderPose> last;
  uint64_t off_reused=0,alternating_reuses=0;
  for(uint32_t frame=0;frame<24;++frame) {
    scene.Step();
    const uint64_t tick=scene.frame/2;
    NativeRenderRegistrySnapshot snapshot;
    snapshot.generation=scene.generation;
    for(const auto& entry:scene.entries) {
      auto moving=std::make_shared<NativeRenderEntry>(*entry);
      if(entry->pose) {
        auto [found,inserted]=motions.try_emplace(entry->pose.get());
        if(inserted) {
          const auto previous=last.find(entry->object);
          found->second={entry->pose,{previous!=last.end() && previous->second->size()==entry->pose->size()?previous->second:nullptr,tick,false}};
        }
        moving->motion=found->second.second;
        last[entry->object]=entry->pose;
      }
      snapshot.entries.push_back(std::move(moving));
    }
    pass.motion={tick,frame%2?.6f:.2f,1,true,true};
    const auto reused=on.Build(snapshot,scene.camera,pass,sources);
    NativeFullFrameModelFrame fresh;
    {
      const NativeReuseOffLatch latch(true);
      Require(!NativeReuseAllowed(),"the latch turns reuse off");
      fresh=off.Build(snapshot,scene.camera,pass,sources);
    }
    Require(NativeReuseAllowed(),"the latch restores reuse");
    NativeFullFrameModelFrame mixed;
    {
      const NativeReuseOffLatch latch(frame%2==0);
      mixed=alternating.Build(snapshot,scene.camera,pass,sources);
    }
    const auto& s=fresh.stats;
    Require(s.failed==0 && s.draws>100 && (frame<2 || s.blended>0),"the reuse-off scene draws and blends");
    Require(s.reused==0 && s.derived==s.draws,"a reuse-off frame carries no object");
    Require(s.cache_hits==0 && s.camera_rows==0,"a reuse-off frame reuses no material row or resolve");
    Require(s.source_hits==0 && s.sourced==s.items,"a reuse-off frame sources every item from the providers");
    off_reused+=off.poses().stats().reused;
    if(frame%2) alternating_reuses+=mixed.stats.reused;
    for(const auto* built:{&fresh,&mixed}) {
      const auto reason=SameModelFrame(reused,*built);
      if(!reason.empty())
        throw std::runtime_error("a reuse-off models frame differs from the reuse-on frame: "+reason+" (frame "+std::to_string(frame)+")");
    }
  }
  Require(off_reused==0,"a reuse-off frame never reuses a pose blend");
  Require(alternating_reuses>0 && on.poses().stats().reused>0,"the reuse-on frames did reuse");
}
}
// clSky's registry row says another pass draws it (the sky pass): an entry of
// such a class is never planned, even visible, posed and in either route.
void OtherPassClasses() {
  const NativeRenderClass sky{.vtable=0x8200284Cu,.name="clSky",.cadence=NativeRenderPoseCadence::Frame,
    .lod=NativeRenderLodKind::None,.instance=412,.pose=384,.other_pass=true};
  NativeRenderRegistrySnapshot snapshot;
  auto opaque=Entry(1,{0,0,100}); opaque->type=&sky; snapshot.entries.push_back(opaque);
  auto filed=Entry(2,{0,0,1000}); filed->type=&sky; filed->mode=1; filed->sort_bias=1; snapshot.entries.push_back(filed);
  snapshot.entries.push_back(Entry(3,{0,0,100}));
  const auto plan=PlanNativeFullFrameModels(snapshot,MakeCamera());
  Require(plan.stats.entries==3 && plan.stats.other_pass==2 && plan.opaque.size()==1 && plan.opaque[0].entry->object==3 &&
    plan.transparent.empty(),"a class drawn by another pass was planned by the models pass");
}
// Motion vectors (NativeFullFrameModelPass::velocity): the previous constants
// swap once per frame, not per Build. A first frame and an unmoved frame list
// nothing; a moved pose lists each moved record's draw with its world now and
// last frame (a record whose world did not move, none); a second Build of
// the same frame (another view) keeps last frame's as previous; an item not
// drawn in the frame before lists nothing; velocity off lists nothing. A draw
// whose vertex shader reads BLENDINDICES is Skinned, with both palettes and
// its weights.
void VelocityBuild(std::shared_ptr<NativeRenderBackend> backend) {
  SkinnedFixture fixture(backend);
  // A second program whose vertex shader skins from BLENDINDICES/BLENDWEIGHT,
  // over geometry that carries them.
  auto skinning=std::make_shared<NativeSceneMaterialProgram>(*fixture.program);
  {
    Effect effect;
    effect.source=R"(
      float4x3 g_mWorldArray[8];
      row_major float4x4 g_mWorld;
      row_major float4x4 g_mViewProjection;
      float3 g_vLights[4];
      struct V { float4 position:SV_Position; float4 color:COLOR0; };
      V VS(float3 position:POSITION0,int4 indices:BLENDINDICES0,float4 weights:BLENDWEIGHT0) {
        V o; float3 skinned=mul(float4(position,1),g_mWorldArray[indices.x])*weights.x;
        o.position=mul(mul(float4(skinned,1),g_mWorld),g_mViewProjection);
        o.color=float4(g_vLights[0],1); return o;
      }
    )";
    skinning->vertex=skinning->reversed_vertex=CompileNativeShader(nullptr,effect,{false,"VS","vs_3_0"},"velocity-skinning.fx");
  }
  std::shared_ptr<const NativeIndexedMesh::RetainedDraw> skinned_geometry;
  {
    std::vector<uint8_t> declaration(36),vertices(128),indices{0,0,0,1,0,2,0,0,0,2,0,3};
    SkinnedFixture::Word(declaration,4,0x2a23b9);
    SkinnedFixture::Word(declaration,12,12); SkinnedFixture::Word(declaration,16,0x1a2286); declaration[21]=2;
    SkinnedFixture::Word(declaration,24,16); SkinnedFixture::Word(declaration,28,0x1a23a6); declaration[33]=1;
    const float points[]{-.125f,-.25f,.5f, -.125f,.25f,.5f, .125f,.25f,.5f, .125f,-.25f,.5f};
    for(size_t v=0;v<4;++v) {
      for(size_t i=0;i<3;++i) SkinnedFixture::Word(vertices,v*32+i*4,std::bit_cast<uint32_t>(points[v*3+i]));
      SkinnedFixture::Word(vertices,v*32+12,0);
      SkinnedFixture::Word(vertices,v*32+16,std::bit_cast<uint32_t>(1.f));
    }
    NativeIndexedMesh mesh(*backend,skinning->vertex,declaration,32,vertices,indices,2);
    skinned_geometry=std::make_shared<const NativeIndexedMesh::RetainedDraw>(mesh.RetainDraw(backend,0,6));
  }
  // Record 0 palette-skinned under pass 0x3000 (the fixture's shader: no
  // BLENDINDICES, so drawn rigid with its record's world), record 1 uploads
  // bone 1; the second entry's record draws under pass 0x3100 (skinning).
  const auto layout=Layout(0x1000,true,3,{Mesh(0,true,false,{Batch(0x2000,{0x3000})}),Mesh(1,false,true,{Batch(0x2100,{0x3000})})});
  const auto skinned_layout=Layout(0x5000,true,3,{Mesh(0,true,false,{Batch(0x6000,{0x3100})})});
  auto entry=Entry(1,{0,0,100},1,layout),other=Entry(2,{1,0,100},1,skinned_layout);
  bool present=true;
  const auto snapshot=[&] {
    NativeRenderRegistrySnapshot result;
    if(present) result.entries.push_back(entry);
    result.entries.push_back(other);
    return result;
  };
  auto camera=MakeCamera();
  for(size_t i=0;i<16;++i) camera.pass.view_projection[i]=std::bit_cast<uint32_t>(i%5?0.f:1.5f);
  auto pass=fixture.Pass();
  pass.velocity=true;
  auto published=std::make_shared<NativeSceneGroupMaterial>();
  published->program=fixture.program; published->constants=fixture.constants;
  auto skinning_published=std::make_shared<NativeSceneGroupMaterial>();
  skinning_published->program=skinning; skinning_published->constants=fixture.constants;
  NativeFullFrameModelSources sources;
  sources.program=[&](uint32_t record) {
    return std::shared_ptr<const NativeSceneGroupMaterial>(record==0x3100?skinning_published:published);
  };
  sources.geometry=[&](const NativeModelBatchLayout& batch,uint32_t) { return batch.address==0x6000?skinned_geometry:fixture.geometry; };
  sources.generation=[] { return uint64_t(1); };
  NativeFullFrameModels models;
  const auto build=[&](uint32_t view) { pass.view=view; return models.Build(snapshot(),camera,pass,sources); };
  const auto move=[](std::shared_ptr<NativeRenderEntry>& moved,size_t bone,float by) {
    auto pose=std::make_shared<std::vector<NativePoseMatrix>>(*moved->pose);
    (*pose)[bone][12]+=by; moved->pose=pose;
  };
  auto frame=build(0);
  Require(frame.stats.drawn==2 && frame.velocity.empty(),"a first frame lists no velocity");
  frame=build(0);
  Require(frame.velocity.empty(),"an unmoved frame lists no velocity");
  const auto before=(*entry->pose)[1];
  move(entry,1,1);
  frame=build(0);
  Require(frame.velocity.size()==1,"one moved record, one velocity draw");
  const auto& rigid=frame.velocity[0];
  Require(rigid.kind==NativeMotionVelocityKind::Rigid && rigid.geometry==fixture.geometry &&
    rigid.world==(*entry->pose)[1] && rigid.previous_world==before,"the moved record's world now and last frame");
  // Another view of the same frame, moved again: the previous stays last frame's.
  move(entry,1,1);
  frame=build(1);
  Require(frame.velocity.size()==1 && frame.velocity[0].previous_world==before && frame.velocity[0].world==(*entry->pose)[1],
    "a second Build of a frame keeps last frame's constants as previous");
  frame=build(0);
  Require(frame.velocity.empty(),"a still frame after a move lists nothing");
  // Not drawn for a frame, then moved: no history.
  present=false;
  build(0);
  present=true;
  move(entry,1,1);
  frame=build(0);
  Require(frame.stats.drawn==2 && frame.velocity.empty(),"an item not drawn in the frame before has no velocity");
  // Off: nothing listed.
  pass.velocity=false;
  move(entry,1,1);
  frame=build(0);
  Require(frame.velocity.empty(),"velocity off lists nothing");
  pass.velocity=true;
  // The skinning shader: both palettes.
  const auto pack=[](const std::vector<NativePoseMatrix>& pose) {
    std::vector<float> palette(pose.size()*kNativeBonePaletteFloats);
    PackNativeBonePalette(pose,palette);
    return palette;
  };
  const auto palette_before=pack(*other->pose);
  move(other,0,2);
  frame=build(0);
  Require(frame.velocity.size()==1 && frame.velocity[0].kind==NativeMotionVelocityKind::Skinned &&
    frame.velocity[0].geometry==skinned_geometry && frame.velocity[0].weighted,"a BLENDINDICES shader's draw is skinned, weighted");
  Require(*frame.velocity[0].palette==pack(*other->pose) && *frame.velocity[0].previous_palette==palette_before,
    "the skinned draw carries both palettes");
}
int main(int argc,char** argv) {
  // --models-bench: ModelFrames runs 600 frames on D3D11 and prints its per-frame timings.
  models_bench=argc>1 && std::string_view(argv[1])=="--models-bench";
  try {
    if(models_bench) {
      const std::shared_ptr<NativeRenderBackend> device(CreateNativeD3D11Backend({true,false}));
      ModelFrames(device);
      UfoFrames(device);
      return 0;
    }
    Visibility(); WingArchiveReplacement(); MovingVisibility(); Lod(); Constants(); SortKeys(); Instancing(); OpaqueOrderAroundBlending(); InstancedWorlds(); BaseState();
    SourceTable(); SourceMemo(); MaterialCache(); RigidInstancing(); InstancedCache(); BrokenObjects(); OtherPassClasses();
    AttachmentsFollowTheModel(); PoseSource(); ObjectConstantOverrides(); PoolCallOrder(); PoolCarry(); GatherWalk();
    // The skinned material path against full captures, on both backends (WARP).
    for(int backend=0;backend<2;++backend) {
      NativeD3D12Options options; options.prefer_warp=true;
      const std::shared_ptr<NativeRenderBackend> device=backend?std::shared_ptr<NativeRenderBackend>(CreateNativeD3D12Backend(options)):
        std::shared_ptr<NativeRenderBackend>(CreateNativeD3D11Backend({true,false}));
      PaletteCapture(device); SkinnedBuild(device); AttachmentBuild(device); PersistentDraws(device); MemoDrivenBuild(device); UnpublishedMaterial(device); BlendingKeepsItsPlace(device); ObjectConstantBuild(device); ObjectPatches(device); PoolCarryFrames(device); ModelFrames(device); VelocityBuild(device);
      ReuseOffFrames(device); UfoFrames(device);
    }
  } catch(const std::exception& error) {
    std::cerr<<"FAILED: "<<error.what()<<"\n";
    return 1;
  }
  std::cout<<"native full-frame models tests passed\n";
  return 0;
}
