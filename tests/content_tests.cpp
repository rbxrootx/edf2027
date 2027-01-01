#include "arsenal.h"
#include "parameters.h"
#include "scene_data.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace edf::content;
namespace {
using File=std::vector<uint8_t>;
void Require(bool ok,const char* label) {
  if(!ok) throw std::runtime_error(label);
}
template<class F> void Reject(F&& f,const char* label) {
  try { f(); } catch(const std::runtime_error&) {return;}
  throw std::runtime_error(label);
}
void Set(File& f,size_t p,uint32_t n,bool big=false) {
  for(size_t i=0;i<4;++i) f.at(p+(big?3-i:i))=uint8_t(n>>(8*i));
}
void Text(File& f,size_t p,std::string_view s,bool big=false) {
  for(char c:s) { f.at(p+size_t(big))=uint8_t(c);p+=2; }
}
void Compression() {
  const File cmpl={'C','M','P','L',0,0,0,6,7,'a','b','c',0xfe,0xe0};
  auto raw=Decode(Encoding::Cmpl,cmpl,6);
  Require(std::string(raw.begin(),raw.end())=="abcabc","CMPL overlap");
  Reject([&]{Decode(Encoding::Cmpl,cmpl,5);},"CMPL size");
  Reject([&]{Decode(Encoding::Cmpl,Bytes(cmpl).first(13),6);},"truncated CMPL");
  File cri(274);
  std::memcpy(cri.data(),"CRILAYLA",8);
  Set(cri,8,1); Set(cri,12,2);
  cri[17]='Z'>>1;
  cri[18]='H';
  auto unpacked=Decode(Encoding::CriLayla,cri,257);
  Require(unpacked.size()==257 && unpacked.front()=='H' && unpacked.back()=='Z',"CRILAYLA literal");
  cri[17]=0x80;
  Reject([&]{Decode(Encoding::CriLayla,cri,257);},"bad history");
  Reject([&]{Decode(Encoding::CriLayla,cri,256);},"CRILAYLA size");
}
void Sgo(bool big) {
  File f(120);
  const auto put=[&](size_t p,uint32_t n){Set(f,p,n,big);};
  put(0,0x004f4753);put(4,258);put(8,1);put(12,32);put(16,1);put(20,44);
  put(32,0);put(36,2);put(40,32);
  put(44,8);put(48,0);Text(f,52,"value",big);
  put(64,2); put(72,std::bit_cast<uint32_t>(1.25f));
  put(76,4);put(80,2);put(84,20);f[96]=171;f[97]=29;
  const Parameters p(f);
  Require(p.Get("value").Child(0).Number()==1.25f,"float value");
  auto blob=p.Get("value").Child(1).Blob();
  Require(blob.size()==2 && blob[1]==29,"SGO blob");
  Require(!p.Get("value").Child(2).valid() && !p.Get("missing").valid(),"nonexistent field");
  put(80,1000);
  Reject([&]{p.Get("value").Child(1).Blob();},"overlong blob");
  put(40,0xffffffff);
  Reject([&]{p.Get("value");},"array overflow");
  put(20,0xfffffffe);
  Reject([&]{Parameters invalid(f);},"name offsets");
}
void Metadata() {
  File pack(164);
  std::memcpy(pack.data(),"SSA",3); Set(pack,4,0x110);Set(pack,8,112);Set(pack,20,1);Set(pack,24,40);
  Set(pack,40,32);Set(pack,44,52);Set(pack,64,112);Text(pack,72,"fixture.mdb");
  std::memcpy(pack.data()+112,"MDB0",4);Set(pack,116,20);
  Catalog catalog;
  catalog.Index(pack,0);
  const Record* entry=catalog.Find("Fixture.MDB");
  Require(entry && entry->stored==52 && entry->offset==112 && entry->kind==Kind::Model,"group lookup");
  auto model=InspectModel(Bytes(pack).subspan(112));
  Require(model.parts.empty() && model.bones.empty(),"empty model");
  Set(pack,112+16,16381);
  Reject([&]{InspectModel(Bytes(pack).subspan(112));},"oversized skeleton");
  Set(pack,64,0xffffff00u); Catalog bad;bad.Index(pack,0);Require(bad.records.empty(),"outside group");
  File m(74);std::memcpy(m.data(),"CAS",3);Set(m,8,12);std::memcpy(m.data()+12,"CANM",4);Set(m,16,512);
  Set(m,36,2);Set(m,40,32);Set(m,44,8);Set(m,48,14);Text(m,52,"root");Text(m,62,"arm");
  auto motion=InspectMotion(m);
  model.bones={"arm","other"};
  auto match=Compare(model,motion);
  Require(match.shared==1 && match.model_only[0]=="other" && match.motion_only[0]=="root","bone identity");
  Set(m,8,0xffffffff);Reject([&]{InspectMotion(m);},"bad CAS offset");
  Set(m,8,12);Set(m,44,0xffffffff);Reject([&]{InspectMotion(m);},"bad bone name");
  File surrogate{0x00,0xd8,0,0};Reject([&]{Utf16(surrogate,0,false);},"bad surrogate");
}
void Actor() {
  File f(1024);
  const auto field=[&](size_t p,uint32_t type,uint32_t count,uint32_t value) {
    Set(f,p,type); Set(f,p+4,count); Set(f,p+8,value);
  };
  const auto label=[&](size_t index,size_t to,std::string_view name) {
    const size_t p=32+8*index;
    Set(f,p,uint32_t(to-p));Set(f,p+4,uint32_t(index));Text(f,to,name);
  };
  const auto str=[&](size_t p,size_t to,std::string_view text) {
    field(p,3,uint32_t(text.size()),uint32_t(to-p));Text(f,to,text);
  };
  Set(f,0,0x004f4753); Set(f,4,258); Set(f,8,4);Set(f,12,64);Set(f,16,3);Set(f,20,32);
  label(0,240,"xgs_scene_object_class");label(1,300,"animation_model");
  label(2,346,"soldier_weapon_slot");label(3,396,"soldier_load_weapon");
  str(64,460,"Pilot");field(76,0,3,36);field(88,0,1,132);field(100,0,0,0);
  field(112,0,3,36);str(124,496,"test.cas");field(136,4,200,504);
  str(148,534,"test.mrab");str(160,558,"test.mdb");field(172,0,1,12);
  field(184,0,2,12);str(196,602,"low.mdb");field(208,2,0,std::bit_cast<uint32_t>(15.f));
  const auto m=640;
  Set(f,m,0x42414d);Set(f,m+8,3);Set(f,m+12,0x00010001);Set(f,m+20,36);Set(f,m+24,76);
  Set(f,m+36,0x10000);Set(f,m+40,44);Set(f,m+44,96);Set(f,m+48,112);Set(f,m+84,132);
  Text(f,m+96,"jet");Text(f,m+112,"bone");Text(f,m+132,"idle");
  ActorTable t;
  auto a=InspectActor(f);
  Require(a && a->Player() && a->type=="Pilot" && a->models.size()==2,"player model");
  Require(a->bindings==1 && a->actions.front()=="idle" &&
          a->attachment_targets.at("jet")=="bone","binding references");
  Require(a->models[1].name=="low.mdb" && a->models[1].distance==15,"LOD");
  t.entries.push_back(*a);
  Set(f,16,4);auto npc=InspectActor(f);
  Require(npc && npc->fixed_equipment && !npc->Player(),"exclude AI rows");
  t.entries.push_back(*npc);
  Require(t.Player("Pilot")==&t.entries[0],"unique player");
  t.entries.push_back(*a);
  Require(!t.Player("Pilot"),"ambiguous class");
  Set(f,m+40,0xfffffff0);Reject([&]{InspectActor(f);},"bad binding offset");
  Set(f,m+40,44);Set(f,216,0);Reject([&]{InspectActor(f);},"zero LOD distance");
}

void Maps() {
  File r(144);
  Set(r,0,0x00504d52,true);Set(r,4,1,true);Set(r,32,1,true);Set(r,36,48,true);
  Set(r,48,1,true);Set(r,52,32,true);Set(r,60,96,true);
  Set(r,104,1,true);Set(r,108,32,true);
  auto points=InspectPlacements(r);
  Require(points.entries[3]==1 && points.groups[3]==1 && !points.entries[0],"placement table");
  File f(222);
  std::memcpy(f.data(),"MARC",4);
  Set(f,4,5);Set(f,8,36);Set(f,12,144);Set(f,16,144);Set(f,24,1);Set(f,28,180);Set(f,32,9);
  std::memcpy(f.data()+36,r.data(),r.size());Text(f,180,"map.rmpa");
  Set(f,198,uint32_t(-18));Set(f,202,36);Set(f,206,144);
  MapIndex index;
  InspectMap(f,index);
  Require(index.archives==1 && index.inside==1 && index.entries[3]==1,"embedded placement table");
  Set(f,206,0xfffffff0);Reject([&]{InspectMap(f,index);},"bad map member size");
  Require(index.archives==1,"invalid archive partially counted");
  File camera(160);
  const auto put=[&](size_t p,uint32_t n){Set(camera,p,n,true);};
  put(0,0x00504d52);put(4,1);put(24,1);put(28,48);
  put(52,112);put(72,1);put(76,32);put(104,2);put(108,48);
  Require(InspectPlacements(camera).entries[2]==2,"camera section");
  put(108,0xfffffff0);Reject([&]{InspectPlacements(camera);},"bad camera table");
  Set(r,108,0xfffffff0,true);Reject([&]{InspectPlacements(r);},"placement overflow");
}
void Kits() {
  auto start=StarterWeapons();auto version=ArsenalFingerprint(start);
  Require(start.size()==2 && start[0].capacity==500 && start[1].capacity==1,"starter magazines");
  Require(start[0].lifetime*start[0].speed==30 && start[1].explosion==10,"starter ranges");
  start[0].name="local";Require(ArsenalFingerprint(start)==version,"localized inventory mismatch");
  ++start[1].damage;Require(ArsenalFingerprint(start)!=version,"network stat mismatch");
}
}
int main(){
  Compression(); Sgo(false); Sgo(true); Metadata(); Actor(); Maps(); Kits();
  std::cout<<"Content readers, bounds, rig identity and equipment compatibility passed\n";
}
