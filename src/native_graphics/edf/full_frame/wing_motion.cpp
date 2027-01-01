#include "wing_motion.h"
#include <rex/logging.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
namespace edf::native { namespace {
using Bytes=std::vector<uint8_t>;
void Check(const Bytes& b,size_t p,size_t count,size_t stride){
  if(!stride||p>b.size()||count>(b.size()-p)/stride)throw std::runtime_error("Wing CANM table outside archive record");
}
uint16_t U16(const Bytes& b,size_t p){Check(b,p,1,2);return uint16_t(b[p])|(uint16_t(b[p+1])<<8);}
uint32_t U32(const Bytes& b,size_t p){return uint32_t(U16(b,p))|(uint32_t(U16(b,p+2))<<16);}
float F32(const Bytes& b,size_t p){return std::bit_cast<float>(U32(b,p));}
std::string Name(const Bytes& b,size_t p){
  std::string out;
  for(size_t i=0;i<256;++i){const auto c=U16(b,p+i*2);if(!c)return out;if(c>127)throw std::runtime_error("non-ASCII Wing bone or action name");out.push_back(char(c));}
  throw std::runtime_error("Wing CANM name too long");
}
using Matrix=std::array<float,16>;
Matrix Identity(){return {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};}
Matrix Multiply(const Matrix& a,const Matrix& b){
  Matrix out{};for(size_t r=0;r<4;++r)for(size_t c=0;c<4;++c)for(size_t k=0;k<4;++k)out[r*4+c]+=a[r*4+k]*b[k*4+c];return out;
}
Matrix Local(std::array<float,3> p,std::array<float,3> r,std::array<float,3> s){
  const float cx=std::cos(r[0]),sx=std::sin(r[0]),cy=std::cos(r[1]),sy=std::sin(r[1]),cz=std::cos(r[2]),sz=std::sin(r[2]);
  Matrix scale{s[0],0,0,0,0,s[1],0,0,0,0,s[2],0,0,0,0,1};
  Matrix x{1,0,0,0,0,cx,sx,0,0,-sx,cx,0,0,0,0,1};
  Matrix y{cy,0,-sy,0,0,1,0,0,sy,0,cy,0,0,0,0,1};
  Matrix z{cz,sz,0,0,-sz,cz,0,0,0,0,1,0,0,0,0,1};
  Matrix translation=Identity();translation[12]=p[0];translation[13]=p[1];translation[14]=p[2];
  return Multiply(Multiply(Multiply(Multiply(scale,x),y),z),translation);
}
std::array<float,3> Position(const Matrix& m,const std::array<float,3>& p){return {
  p[0]*m[0]+p[1]*m[4]+p[2]*m[8]+m[12],
  p[0]*m[1]+p[1]*m[5]+p[2]*m[9]+m[13],
  p[0]*m[2]+p[1]*m[6]+p[2]*m[10]+m[14]};}
std::array<float,3> Direction(const Matrix& m,const std::array<float,3>& p){return {
  p[0]*m[0]+p[1]*m[4]+p[2]*m[8],
  p[0]*m[1]+p[1]*m[5]+p[2]*m[9],
  p[0]*m[2]+p[1]*m[6]+p[2]*m[10]};}
} // namespace
WingMotion::WingMotion(const wing::ModelAsset& asset){
  const auto& m=asset.bytes;
  Bytes a=asset.motion_bytes;
  if(a.size()>=12 && std::memcmp(a.data(),"CAS\0",4)==0){
    const auto offset=U32(a,8);
    if(offset<12||offset>=a.size())throw std::runtime_error("invalid Wing CAS motion offset");
    a=Bytes(a.begin()+offset,a.end());
  }
  if(a.size()<32||std::memcmp(a.data(),"CANM",4)||U32(a,4)!=512)throw std::runtime_error("unsupported Wing CANM");
  if(m.size()<48||std::memcmp(m.data(),"MDB0",4))throw std::runtime_error("missing Wing MDB");
  const auto bone_count=U32(m,16),bone_start=U32(m,20);
  if(bone_count!=asset.layout.bones.size()||bone_count>4096)throw std::runtime_error("Wing bone count changed");
  Check(m,bone_start,bone_count,192);
  for(size_t i=0;i<bone_count;++i){
    const auto p=bone_start+i*192;Bone bone;bone.parent=int32_t(U32(m,p+4));
    if(bone.parent>=int(i)||bone.parent<-1)throw std::runtime_error("Wing bone hierarchy is not ordered");
    for(size_t k=0;k<16;++k){bone.local[k]=F32(m,p+32+k*4);bone.invbind[k]=F32(m,p+96+k*4);}
    bones_.push_back(bone);
  }
  const auto name_count=U32(a,24),name_start=U32(a,28),point_count=U32(a,16),point_start=U32(a,20);
  const auto clip_count=U32(a,8),clip_start=U32(a,12);
  if(name_count>4096||point_count>1000000||clip_count>32768)throw std::runtime_error("Wing CANM exceeds limits");
  Check(a,name_start,name_count,4);Check(a,point_start,point_count,32);Check(a,clip_start,clip_count,28);
  std::unordered_map<std::string,int> model_names;
  for(size_t i=0;i<asset.layout.bones.size();++i)model_names.emplace(asset.layout.bones[i],int(i));
  std::vector<int> motion_to_model;
  for(size_t i=0;i<name_count;++i){const auto p=name_start+i*4;const auto delta=int32_t(U32(a,p));
    if(delta<0||size_t(delta)>a.size()-p)throw std::runtime_error("bad Wing CANM bone name");
    const auto name=Name(a,p+delta);const auto it=model_names.find(name);
    motion_to_model.push_back(it==model_names.end()?-1:it->second);
  }
  for(size_t i=0;i<point_count;++i){
    const auto p=point_start+i*32;Point point;point.keyed=U16(a,p)!=0;point.count=U16(a,p+2);
    for(size_t j=0;j<3;++j){point.base[j]=F32(a,p+4+j*4);point.speed[j]=F32(a,p+16+j*4);}
    if(point.keyed){const auto delta=int32_t(U32(a,p+28));
      if(delta<0||size_t(delta)>a.size()-p||point.count>65535)throw std::runtime_error("bad Wing CANM keyframes");
      const auto at=p+size_t(delta);Check(a,at,point.count,6);
      for(size_t j=0;j<point.count;++j)point.values.push_back({U16(a,at+j*6),U16(a,at+j*6+2),U16(a,at+j*6+4)});
    }
    points_.push_back(std::move(point));
  }
  for(size_t i=0;i<clip_count;++i){
    const auto p=clip_start+i*28;Clip clip;clip.seconds=F32(a,p+8);clip.frames=U32(a,p+16);
    const auto name_delta=int32_t(U32(a,p+4)),track_delta=int32_t(U32(a,p+24));
    const auto track_count=U32(a,p+20);
    if(name_delta<0||track_delta<0||size_t(name_delta)>a.size()-p||size_t(track_delta)>a.size()-p||track_count>4096||clip.frames>65535)
      throw std::runtime_error("bad Wing CANM clip");
    const auto name=Name(a,p+name_delta);
    const auto at=p+size_t(track_delta);Check(a,at,track_count,8);
    for(size_t j=0;j<track_count;++j){const auto t=at+j*8;const auto id=U16(a,t);Track track;
      track.bone=id<motion_to_model.size()?motion_to_model[id]:-1;
      track.position=int16_t(U16(a,t+2));track.rotation=int16_t(U16(a,t+4));track.scale=int16_t(U16(a,t+6));
      for(int channel:{track.position,track.rotation,track.scale})if(channel>=int(points_.size()))throw std::runtime_error("bad Wing CANM point index");
      clip.tracks.push_back(track);
    }
    summaries_.push_back({name,clip.frames,clip.seconds});actions_.push_back(std::move(clip));
  }
}
std::array<float,3> WingMotion::Sample(int id,uint32_t frame,std::array<float,3> fallback) const{
  if(id<0)return fallback;
  const auto& point=points_.at(size_t(id));auto value=point.base;
  if(point.keyed&&!point.values.empty())for(size_t k=0;k<3;++k)
    value[k]+=float(point.values[std::min<size_t>(frame,point.values.size()-1)][k])*point.speed[k];
  return value;
}
bool WingMotion::Skin(uint32_t index,float seconds,const std::vector<WingSkinVertex>& skin,
  const std::vector<std::array<float,8>>& bind_vertices,std::vector<std::array<float,8>>& output,
  std::vector<std::array<float,16>>* bone_world) const{
  if(index>=actions_.size()||skin.size()!=bind_vertices.size())return false;
  const auto& clip=actions_[index];if(!clip.frames)return false;
  // CANM duration is stored in game ticks. The original per-clip duration
  // determines the sample rate, so flight and run cycles keep their own pace.
  const float duration=clip.seconds>1.f&&std::isfinite(clip.seconds)?clip.seconds:float(clip.frames)*4.f;
  const uint32_t frame=uint32_t(std::max(0.f,seconds)*60.f*float(clip.frames)/duration)%clip.frames;
  std::vector<Matrix> local,world,transforms;
  for(const auto& bone:bones_)local.push_back(bone.local);
  for(const auto& track:clip.tracks){
    if(track.bone<0)continue;
    const auto& rest=bones_[track.bone].local;
    const auto position=Sample(track.position,frame,{rest[12],rest[13],rest[14]});
    const auto rotation=Sample(track.rotation,frame,{0,0,0});
    const auto scale=Sample(track.scale,frame,{1,1,1});
    if(track.rotation>=0||track.scale>=0)local[track.bone]=Local(position,rotation,scale);
    else {local[track.bone][12]=position[0];local[track.bone][13]=position[1];local[track.bone][14]=position[2];}
  }
  world.reserve(bones_.size());transforms.reserve(bones_.size());
  for(size_t i=0;i<bones_.size();++i){
    world.push_back(bones_[i].parent<0?local[i]:Multiply(local[i],world[size_t(bones_[i].parent)]));
    transforms.push_back(Multiply(bones_[i].invbind,world.back()));
  }
  output.resize(bind_vertices.size());
  for(size_t i=0;i<output.size();++i){
    const auto& source=bind_vertices[i];const auto& influences=skin[i];auto& target=output[i];target=source;
    std::array<float,3> pos{},normal{};float total=0;
    for(size_t j=0;j<4;++j){const auto weight=influences.weights[j];const auto id=influences.joints[j];
      if(!(weight>0)||id>=transforms.size())continue;
      const auto p=Position(transforms[id],{source[0],source[1],source[2]});
      const auto n=Direction(transforms[id],{source[3],source[4],source[5]});
      for(size_t k=0;k<3;++k){pos[k]+=weight*p[k];normal[k]+=weight*n[k];}total+=weight;
    }
    if(total>0){for(size_t k=0;k<3;++k){target[k]=pos[k]/total;target[k+3]=normal[k]/total;}}
    if(!std::isfinite(target[0])||!std::isfinite(target[1])||!std::isfinite(target[2])||
       std::abs(target[0])>10||std::abs(target[1])>10||std::abs(target[2])>10){
      static bool warned=false;
      if(!warned){warned=true;REXLOG_WARN("Wing MDB animation pose invalid: clip={} frame={} vertex={} bind=({:.2f},{:.2f},{:.2f}) result=({:.2f},{:.2f},{:.2f}) weights={:.3f},{:.3f},{:.3f},{:.3f} joints={},{},{},{}",
        summaries_[index].name,frame,i,source[0],source[1],source[2],target[0],target[1],target[2],
        influences.weights[0],influences.weights[1],influences.weights[2],influences.weights[3],
        influences.joints[0],influences.joints[1],influences.joints[2],influences.joints[3]);}
      return false;
    }
  }
  if(bone_world)*bone_world=std::move(world);
  return true;
}
} // namespace edf::native
