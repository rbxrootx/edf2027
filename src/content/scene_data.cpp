#include "scene_data.h"
#include "parameters.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <sstream>
#include <stdexcept>

namespace edf::content {
namespace {
size_t Check(Bytes b,size_t pos,size_t count,size_t stride,size_t limit) {
  if(count>limit || pos>b.size() || !stride || count>(b.size()-pos)/stride)
    throw std::runtime_error("invalid resource table bounds");
  return pos;
}
size_t Table(Bytes b,size_t off,size_t stride,size_t limit) {
  return Check(b,Word(b,off+4),Word(b,off),stride,limit);
}
std::string Ascii(Bytes b,size_t p) {
  std::string s;
  for(;p<b.size() && s.size()<64;++p) {
    if(!b[p]) return s;
    if(b[p]<32 || b[p]>=127) throw std::runtime_error("invalid vertex attribute");
    s+=char(b[p]);
  }
  throw std::runtime_error("unbounded vertex attribute");
}
std::string Key(std::string s) {
  for(auto& c:s) if(c>='A' && c<='Z') c=char(c+32);
  return s;
}
uint16_t HalfWord(Bytes b,size_t p) {
  Check(b,p,1,2,1);
  return uint16_t(b[p]) | uint16_t(b[p+1])<<8;
}
bool Stage(Bytes b,uint32_t& stage) {
  if(b.size()<32 || Word(b,0)!=0x43425844 || Word(b,24)!=b.size()) return false;
  const size_t chunks=Word(b,28);
  Check(b,32,chunks,4,128);
  for(size_t i=0;i<chunks;++i) {
    const size_t p=Word(b,32+i*4);
    const auto tag=Word(b,p),bytes=Word(b,p+4);
    Check(b,p+8,bytes,1,b.size());
    if((tag==0x52444853 || tag==0x58454853) && bytes>=8) {
      stage=Word(b,p+8)>>16;
      return stage<=5;
    }
  }
  return false;
}
} // namespace

namespace {
std::vector<std::string> BindingNames(Bytes b,std::map<std::string,std::string>* targets=nullptr) {
  if(b.size()<36 || std::memcmp(b.data(),"MAB\0",4) || Word(b,8)!=3) return {};
  const auto bones=HalfWord(b,12),actions=HalfWord(b,14);
  const auto groups=Check(b,Word(b,20),bones,8,4096);
  if(targets) {
    size_t total=0;
    for(size_t i=0;i<bones;++i) {
      const size_t group=groups+8*i;
      const size_t count=HalfWord(b,group+2);
      const size_t nodes=Check(b,Word(b,group+4),count,32,4096);
      if((total+=count)>16384) throw std::runtime_error("too many actor attachments");
      for(size_t j=0;j<count;++j) {
        const size_t p=nodes+j*32;
        const auto label=Word(b,p),target=Word(b,p+4);
        if(label && target) targets->try_emplace(Utf16(b,label,false),Utf16(b,target,false));
      }
    }
  }
  const auto rows=Check(b,Word(b,24),actions,16,32768);
  std::vector<std::string> result;
  for(size_t i=0;i<actions;++i) {
    const size_t p=rows+16*i;
    const auto name=Word(b,p+8);
    if(name) result.push_back(Utf16(b,name,false));
  }
  return result;
}
void ReadVariant(ActorInfo& actor,Field fields) {
  if(fields.type()!=0 || fields.size()<2) return;
  const auto path=fields.Child(0).Text();
  auto name=fields.Child(1).Text();
  if(path.empty() || !Key(name).ends_with(".mdb")) return;
  actor.models.push_back({path,std::move(name)});
  const auto levels=fields.Child(2);
  if(levels.type()!=0) return;
  if(levels.size()>32) throw std::runtime_error("too many model levels");
  float last=0;
  for(size_t j=0;j<levels.size();++j) {
    auto row=levels.Child(j);
    const auto distance=row.Child(1).Number();
    name=row.Child(0).Text();
    if(!distance || *distance<=last || !Key(name).ends_with(".mdb"))
      throw std::runtime_error("invalid model level");
    actor.models.push_back({path,std::move(name),*distance});
    last=*distance;
  }
}
std::vector<std::string> StringArray(Field values) {
  std::vector<std::string> result;
  if(values.type()!=0 || values.size()>64) return result;
  for(size_t i=0;i<values.size();++i) {
    auto s=values.Child(i).Text();
    if(!s.empty()) result.push_back(std::move(s));
  }
  return result;
}
} // namespace

std::optional<ActorInfo> InspectActor(Bytes b) {
  Parameters p(b);
  if(p.names()>512) return {};
  ActorInfo actor;
  actor.type=p.Get("xgs_scene_object_class").Text();
  if(actor.type.empty() || actor.type.starts_with("Weapon_")) return {};
  const auto animation=p.Get("animation_model");
  if(animation.type()!=0) return {};
  const auto variants=animation.Child(0);
  if(variants.type()!=0 || variants.size()>32) return {};
  if(variants.Child(0).type()==3) ReadVariant(actor,variants);
  else for(size_t i=0;i<variants.size();++i) ReadVariant(actor,variants.Child(i));
  if(actor.models.empty()) return {};
  actor.motion=animation.Child(1).Text();
  actor.actions=BindingNames(animation.Child(2).Blob(),&actor.attachment_targets);
  actor.appeals=BindingNames(p.Get("appeal_animation").Child(0).Blob());
  actor.bindings=actor.actions.size();
  actor.gestures=actor.appeals.size();
  actor.durability=p.Get("game_object_durability").Number().value_or(0);
  const auto slots=p.Get("soldier_weapon_slot");
  if(slots.type()==0) actor.slots=slots.size();
  auto load=p.Get("soldier_load_weapon");
  actor.fixed_equipment=load.valid();
  actor.equipment=StringArray(load);
  actor.booster=p.Get("pale_wing_booster_core").Text();
  actor.streamers=StringArray(p.Get("pale_wing_streamer_setting"));
  return actor;
}

ActorTable InspectActors(const Catalog& c,std::stop_token stop) {
  ActorTable out;
  std::set<std::string> names;
  for(const auto& rec:c.records) if(rec.kind==Kind::Model) names.insert(Key(rec.name));
  size_t visited=0,bytes=0;
  for(const auto& rec:c.records) {
    if(stop.stop_requested()) return {};
    if(rec.kind!=Kind::Parameters || rec.bytes>4u<<20) continue;
    if(++visited>16384 || (bytes+=rec.bytes)>256u<<20)
      throw std::runtime_error("actor scan budget exceeded");
    try {
      auto actor=InspectActor(c.Read(rec,4u<<20));
      if(!actor) continue;
      actor->source=rec.source;
      actor->offset=rec.offset;
      for(auto& model:actor->models) model.resolved=names.contains(Key(model.name));
      out.entries.push_back(std::move(*actor));
    } catch(const std::runtime_error&) { ++out.skipped; }
  }
  return out;
}
const ActorInfo* ActorTable::Player(std::string_view type) const {
  const ActorInfo* player=nullptr;
  for(const auto& a:entries) {
    if(a.type!=type || !a.Player()) continue;
    if(player) return nullptr;  // Two conflicting class definitions.
    player=&a;
  }
  return player;
}
std::string Describe(const ActorInfo& actor) {
  std::ostringstream s;
  s<<actor.type<<" at "<<actor.offset;
  if(actor.Player()) s<<" (player)";
  else if(actor.fixed_equipment) s<<" (fixed loadout)";
  if(actor.durability>0) s<<", base durability "<<actor.durability;
  s<<"\n";
  for(const auto& m:actor.models) {
    if(!m.distance) s<<"  "<<m.bundle<<"\n";
    s<<"    "<<m.name;
    if(m.distance) s<<" at "<<m.distance;
    s<<(m.resolved?" [found]":" [unresolved]")<<"\n";
  }
  if(!actor.motion.empty()) s<<"  Motion reference "<<actor.motion<<"\n";
  if(actor.bindings || actor.gestures)
    s<<"  MAB bindings "<<actor.bindings<<", gesture bindings "<<actor.gestures<<"\n";
  if(!actor.booster.empty()) s<<"  Booster "<<actor.booster<<", streamers "<<actor.streamers.size()<<"\n";
  for(const auto& w:actor.equipment) s<<"  "<<w<<"\n";
  return s.str();
}
ModelInfo InspectModel(Bytes b) {
  if(b.size()<48 || std::memcmp(b.data(),"MDB0",4)) throw std::runtime_error("expected MDB0 model");
  ModelInfo out;
  out.version=Word(b,4);
  if(out.version!=0x14) throw std::runtime_error("unsupported MDB version");
  const auto names=Table(b,8,4,65536);
  const auto bones=Table(b,16,192,4096);
  const auto objects=Table(b,24,16,4096);
  const auto materials=Table(b,32,32,4096);
  const auto textures=Table(b,40,16,8192);
  auto name=[&](size_t i){
    if(i>=Word(b,8)) throw std::runtime_error("invalid model name index");
    const size_t p=names+4*i;
    return Utf16(b,p+Word(b,p),false);
  };
  for(size_t i=0;i<Word(b,16);++i) out.bones.push_back(name(Word(b,bones+i*192+16)));
  for(size_t i=0;i<Word(b,40);++i) {
    const auto p=textures+i*16;
    out.textures.push_back(Utf16(b,p+Word(b,p+8),false));
  }
  for(size_t i=0;i<Word(b,32);++i) {
    const auto p=materials+i*32;
    out.shaders.push_back(Utf16(b,p+Word(b,p+8),false));
    Check(b,p+Word(b,p+12),Word(b,p+16),32,2048);
    Check(b,p+Word(b,p+20),Word(b,p+24),28,2048);
  }
  out.objects=Word(b,24);
  for(size_t i=0;i<out.objects;++i) {
    const size_t p=objects+i*16;
    const auto label=name(Word(b,p+4));
    const auto count=Word(b,p+8);
    const auto meshes=Check(b,p+Word(b,p+12),count,40,8192);
    if(count+out.parts.size()>16384) throw std::runtime_error("too many model parts");
    for(size_t j=0;j<count;++j) {
      const size_t m=meshes+j*40;
      PartInfo part;
      part.name=label;
      part.material=Word(b,m+4);
      part.stride=HalfWord(b,m+16);
      const uint16_t fields=HalfWord(b,m+18);
      const auto layout=Check(b,m+Word(b,m+12),fields,16,64);
      part.vertices=Word(b,m+20);
      part.indices=Word(b,m+32);
      if(part.material>=out.shaders.size() || part.stride>2048 || part.indices%3)
        throw std::runtime_error("invalid mesh record");
      part.vertex_data=Check(b,m+Word(b,m+28),part.vertices,part.stride,4000000);
      part.index_data=Check(b,m+Word(b,m+36),part.indices,2,12000000);
      out.vertices+=part.vertices; out.triangles+=part.indices/3;
      if(out.vertices>8000000 || out.triangles>8000000) throw std::runtime_error("model size limit exceeded");
      for(size_t l=0;l<fields;++l) {
        const auto f=layout+l*16;
        VertexField field{Ascii(b,f+Word(b,f+12)),Word(b,f+8),Word(b,f),Word(b,f+4)};
        if(field.offset>=part.stride) throw std::runtime_error("invalid vertex field offset");
        part.layout.push_back(std::move(field));
      }
      for(size_t k=0;k<part.indices;++k)
        if(HalfWord(b,part.index_data+2*k)>=part.vertices) throw std::runtime_error("invalid mesh index");
      out.parts.push_back(std::move(part));
    }
  }
  return out;
}

MotionInfo InspectMotion(Bytes b) {
  if(b.size()>=12 && std::memcmp(b.data(),"CAS\0",4)==0) {
    const auto p=Word(b,8);
    if(p<12 || p>=b.size()) throw std::runtime_error("bad CAS motion offset");
    b=b.subspan(p);
  }
  if(b.size()<32 || std::memcmp(b.data(),"CANM",4)) throw std::runtime_error("expected CANM animation");
  MotionInfo out;
  out.version=Word(b,4);
  if(out.version!=512) throw std::runtime_error("unsupported animation version");
  const auto bones=Table(b,24,4,4096);
  const auto tracks=Table(b,16,32,1000000);
  const auto clips=Table(b,8,28,32768);
  out.tracks=Word(b,16);
  for(size_t i=0;i<Word(b,24);++i) {
    const size_t p=bones+i*4;
    out.bones.push_back(Utf16(b,p+Word(b,p),false));
  }
  for(size_t i=0;i<out.tracks;++i) {
    const size_t p=tracks+i*32;
    const auto delta=Word(b,p+28);
    if(delta) Check(b,p+delta,HalfWord(b,p+2),6,65535);
  }
  size_t total=0;
  for(size_t i=0;i<Word(b,8);++i) {
    const size_t p=clips+i*28;
    ClipInfo clip;
    if(auto off=Word(b,p+4)) clip.name=Utf16(b,p+off,false);
    clip.frames=Word(b,p+16); clip.channels=Word(b,p+20);
    clip.seconds=std::bit_cast<float>(Word(b,p+8));
    if(!std::isfinite(clip.seconds) || clip.seconds<0 || (total+=clip.channels)>4000000)
      throw std::runtime_error("invalid animation parameters");
    Check(b,p+Word(b,p+24),clip.channels,8,8192);
    out.clips.push_back(std::move(clip));
  }
  return out;
}

RigMatch Compare(const ModelInfo& model,const MotionInfo& motion) {
  RigMatch match;
  const std::set<std::string> source(model.bones.begin(),model.bones.end());
  const std::set<std::string> target(motion.bones.begin(),motion.bones.end());
  for(const auto& bone:source) {
    if(target.contains(bone)) ++match.shared;
    else match.model_only.push_back(bone);
  }
  for(const auto& bone:target) if(!source.contains(bone)) match.motion_only.push_back(bone);
  return match;
}

AssetReport InspectBundle(const Catalog& c,const Record& primary,std::stop_token stop,const ActorInfo* actor) {
  AssetReport r;
  r.name=primary.name;r.group=primary.group;r.offset=primary.offset;
  r.source=primary.source;r.stored=primary.stored;r.decoded=primary.bytes;
  r.model=InspectModel(c.Read(primary));
  std::set<std::string> textures;
  for(const auto& rec:c.records)
    if(rec.kind==Kind::Texture && rec.source==primary.source && rec.group==primary.group)
      textures.insert(Key(rec.name));
  for(const auto& name:r.model.textures) if(textures.contains(Key(name))) ++r.linked_textures;
  if(r.model.bones.empty()) return r;
  std::set<std::string> pending;
  if(actor) {
    r.actions=actor->actions.size();
    r.appeals=actor->appeals.size();
    pending.insert(actor->appeals.begin(),actor->appeals.end());
    auto checkBone=[&](const auto& name) {
      ++r.attachments;
      const auto target=actor->attachment_targets.find(name);
      const auto& bone=target==actor->attachment_targets.end()?name:target->second;
      if(std::find(r.model.bones.begin(),r.model.bones.end(),bone)!=r.model.bones.end()) ++r.found_attachments;
    };
    if(!actor->booster.empty()) checkBone(actor->booster);
    for(const auto& bone:actor->streamers) checkBone(bone);
  }
  size_t count=0;
  for(const auto& rec:c.records) {
    if(stop.stop_requested()) return {};
    if(rec.kind!=Kind::Animation && rec.kind!=Kind::Motion) continue;
    if(++count>4096) throw std::runtime_error("motion scan limit");
    try {
      const auto motion=InspectMotion(c.Read(rec));
      const auto match=Compare(r.model,motion);
      if(match.shared<3 || match.shared*10<r.model.bones.size()*9) continue;
      ++r.animation_sets; r.clips+=motion.clips.size();
      ++r.coverage[match.shared];
      size_t bound=0;
      if(actor) {
        std::set<std::string> labels;
        for(const auto& clip:motion.clips) {
          labels.insert(clip.name);
          r.bound_appeals+=pending.erase(clip.name);
        }
        for(const auto& event:actor->actions) if(labels.contains(event)) ++bound;
      }
      if(bound>r.bound_actions || (bound==r.bound_actions && (match.shared>r.match.shared ||
         (match.shared==r.match.shared && motion.clips.size()>r.best_clips)))) {
        r.bound_actions=bound;
        r.motion=rec.name;r.match=match;r.best_clips=motion.clips.size();
      }
    } catch(const std::runtime_error&) { ++r.skipped; }
  }
  r.unmatched_gestures=std::move(pending);
  return r;
}

PlacedObjects InspectPlacements(Bytes b) {
  const bool big=!b.empty() && !b.front();
  const auto magic=Word(b,0,big);
  if(b.size()<40 || (magic!=0x00504d52 && magic!=0x41504d52) || Word(b,4,big)!=1)
    throw std::runtime_error("unsupported RMP placement header");
  PlacedObjects result;
  for(size_t i=0;i<4;++i) {
    const size_t present=Word(b,8+i*8,big);
    if(!present) continue;
    if(present!=1) throw std::runtime_error("invalid RMP section flag");
    const size_t p=Word(b,12+i*8,big);
    Check(b,p,1,32,1);
    // Camera groups have a different header and 48-byte group records.
    const bool camera=i==2;
    const size_t base=camera?24:0,stride=camera?48:32;
    const size_t groups=Word(b,p+base,big),length=Word(b,p+(camera?4:12),big);
    if(p<40 || length<32 || length>b.size()-p) throw std::runtime_error("invalid RMP section length");
    const auto section=b.subspan(p,length);
    const size_t rows=Check(section,Word(b,p+base+4,big),groups,stride,65535);
    for(size_t j=0;j<groups;++j) {
      const size_t row=rows+stride*j;
      const size_t count=Word(section,row+24,big);
      if(count) Check(section,row+Word(section,row+28,big),count,4,1000000);
      result.entries[i]+=count;
    }
    result.groups[i]=groups;
  }
  return result;
}
namespace {
void MergePlacement(MapIndex& index,const PlacedObjects& data) {
  ++index.placement_files;
  for(size_t i=0;i<4;++i) {
    index.groups[i]+=data.groups[i];
    index.entries[i]+=data.entries[i];
  }
}
}
void InspectMap(Bytes b,MapIndex& index) {
  if(b.size()<36 || Word(b,0)!=0x4352414d || Word(b,4)!=5)
    throw std::runtime_error("unsupported MARC container");
  const size_t start=Word(b,8),length=Word(b,12),count=Word(b,24);
  const size_t names=Word(b,28),chars=Word(b,32);
  if(start<36 || names<start || length>names-start || Word(b,16)>length)
    throw std::runtime_error("invalid MARC payload");
  Check(b,names,chars,2,1000000);
  const size_t table=Check(b,names+2*chars,count,24,65536);
  std::map<std::string,size_t> types;
  std::vector<PlacedObjects> placements;
  bool level=false;
  for(size_t i=0;i<count;++i) {
    const size_t p=table+24*i;
    const int64_t offset=int64_t(p)+std::bit_cast<int32_t>(Word(b,p));
    if(offset<int64_t(names) || offset>=int64_t(table) || offset%2)
      throw std::runtime_error("invalid MARC member name");
    const auto name=Key(Utf16(b.first(table),size_t(offset),false));
    const size_t pos=Word(b,p+4),n=Word(b,p+8);
    if(pos<start || pos>start+length || n>start+length-pos)
      throw std::runtime_error("invalid MARC member bounds");
    auto dot=name.rfind('.');
    auto type=dot==std::string::npos?std::string("unknown"):name.substr(dot+1);
    if(type.size()>12 || type.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789")!=type.npos)
      type="unknown";
    ++types[type];
    const auto payload=b.subspan(pos,n);
    if(type=="rmpa") placements.push_back(InspectPlacements(payload));
    if(type=="mapb" && n>=8 && !std::memcmp(payload.data(),"MAPB",4)) level=true;
  }
  // Publish counts only after validating the entire archive.
  for(const auto& [name,n]:types) index.members[name]+=n;
  for(const auto& placement:placements) MergePlacement(index,placement);
  ++index.archives;
  index.levels+=level;
  index.inside+=placements.size();
}
MapIndex InspectMaps(const Catalog& catalog,std::stop_token stop) {
  MapIndex index;
  size_t bytes=0,records=0;
  for(const auto& rec:catalog.records) {
    if(stop.stop_requested()) return {};
    if(rec.kind!=Kind::Placement && rec.kind!=Kind::Map) continue;
    if(++records>16384 || (bytes+=rec.bytes)>(2ull<<30)) throw std::runtime_error("map scan budget exceeded");
    try {
      const auto b=catalog.Read(rec);
      if(rec.kind==Kind::Placement) MergePlacement(index,InspectPlacements(b));
      else InspectMap(b,index);
    } catch(const std::runtime_error&) { ++index.rejected; }
  }
  return index;
}
std::string Describe(const MapIndex& index) {
  std::ostringstream s;
  s<<"MARC archives "<<index.archives<<", with MAPB "<<index.levels
   <<", rejected records "<<index.rejected<<"\n";
  for(const auto& [key,n]:index.members) s<<"  ."<<key<<" "<<n<<"\n";
  s<<"Placement files "<<index.placement_files<<", including "<<index.inside<<" inside archives\n";
  constexpr const char* names[]={"routes","shapes","cameras","spawns"};
  for(size_t i=0;i<4;++i)
    s<<"  "<<names[i]<<": "<<index.groups[i]<<" groups, "<<index.entries[i]<<" entries\n";
  return s.str();
}
Shaders InspectShaders(const Catalog& catalog,std::stop_token stop) {
  Shaders stats;
  for(const auto& rec:catalog.records) {
    if(stop.stop_requested()) return stats;
    if(rec.kind!=Kind::Parameters || rec.bytes>16u<<20) continue;
    try {
      auto d=catalog.Read(rec,16u<<20);
      Parameters p(d);
      if(p.names()>256 || (!p.Get("Forward").valid() && !p.Get("Deferred").valid())) continue;
      ++stats.groups;
      // Bytecode is inspected as data, never executed or handed to a driver.
      std::set<const uint8_t*> visited;
      for(size_t i=0;i<p.names();++i) {
        auto rows=p.Value(p.Index(i));
        if(rows.type()!=0 || rows.size()>256) continue;
        for(size_t j=0;j<rows.size();++j) {
          auto row=rows.Child(j);
          if(row.type()!=0 || row.size()>16) continue;
          for(size_t k=0;k<row.size();++k) {
            auto bytes=row.Child(k).Blob();
            if(bytes.empty() || !visited.insert(bytes.data()).second) continue;
            uint32_t stage=0;
            if(Stage(bytes,stage)) {
              ++stats.programs; ++stats.stages[stage]; ++stats.passes[p.Name(i)];
            } else ++stats.invalid;
          }
        }
      }
    } catch(const std::runtime_error&) { ++stats.invalid; }
  }
  return stats;
}

std::string Describe(const AssetReport& r) {
  const auto& m=r.model;
  std::ostringstream s;
  s<<r.name<<" (MDB0 v"<<m.version<<") at "<<r.offset<<", "<<r.decoded<<" bytes decoded\n"
   <<m.objects<<" objects, "<<m.parts.size()<<" meshes, "<<m.vertices<<" vertices, "<<m.triangles<<" triangles\n"
   <<m.bones.size()<<" bones, "<<m.shaders.size()<<" materials, "<<r.linked_textures<<"/"<<m.textures.size()<<" local textures\n";
  std::set<std::string> shaders(m.shaders.begin(),m.shaders.end());
  for(const auto& shader:shaders) s<<"  "<<shader<<"\n";
  if(!r.motion.empty()) {
    s<<r.animation_sets<<" motion sets with at least 90% bone overlap, "<<r.clips<<" clip records\n"
     <<"Best match "<<r.motion<<", "<<r.best_clips<<" clips, "<<r.match.shared<<" shared bone names\n";
    if(r.actions) s<<"  Named action matches "<<r.bound_actions<<"/"<<r.actions
                   <<", separate gesture matches "<<r.bound_appeals<<"/"<<r.appeals<<"\n";
    for(const auto& n:r.unmatched_gestures) s<<"  Gesture without a compatible clip: "<<n<<"\n";
    if(r.attachments) s<<"  Named attachment matches "<<r.found_attachments<<"/"<<r.attachments<<"\n";
    for(const auto& name:r.match.model_only) s<<"  Model only: "<<name<<"\n";
    for(const auto& name:r.match.motion_only) s<<"  Motion only: "<<name<<"\n";
  }
  return s.str();
}
} // namespace edf::content
