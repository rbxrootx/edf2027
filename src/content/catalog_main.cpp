#include "arsenal.h"
#include "scene_data.h"
#include <algorithm>
#include <cctype>
#include <iostream>
#include <set>

using namespace edf::content;

int main(int argc,char** argv) {
  try {
    Catalog cat;
    const char* usage="edf_content_scan [--find TEXT] [--model NAME.mdb] [--model-layout] [--model-bones] [--motion-clips] [--actors] [--class NAME] [--armory] [--equipment] [--maps] [--shaders] FILE ...\n";
    if(argc<2) { std::cout<<usage;return 2; }
    std::string query,model,type;
    bool weapons=false,shaders=false,actors=false,maps=false,equipment=false,model_layout=false,model_bones=false,motion_clips=false;
    for(int i=1;i<argc;++i) {
      const std::string_view opt=argv[i];
      if(opt=="--help") {std::cout<<usage; return 0;}
      if(opt=="--find" && i+1<argc) query=argv[++i];
      else if(opt=="--model" && i+1<argc) model=argv[++i];
      else if(opt=="--model-layout") model_layout=true;
      else if(opt=="--model-bones") model_bones=true;
      else if(opt=="--motion-clips") motion_clips=true;
      else if(opt=="--maps") maps=true;
      else if(opt=="--actors") actors=true;
      else if(opt=="--class" && i+1<argc) type=argv[++i];
      else if(opt=="--armory") weapons=true;
      else if(opt=="--equipment") weapons=equipment=true;
      else if(opt=="--shaders") shaders=true;
      else if(opt.starts_with("--")) { std::cerr<<usage;return 2; }
      else cat.Mount(argv[i]);
    }
    if(cat.sources.empty()) {std::cerr<<usage;return 2;}
    auto lower=[](std::string s){for(auto& c:s)c=char(std::tolower((unsigned char)c));return s;};
    std::array<size_t,size_t(Kind::Count)> counts{};
    query=lower(query);
    for(const auto& r:cat.records) {
      ++counts[size_t(r.kind)];
      if(!query.empty() && lower(r.name).find(query)!=std::string::npos)
        std::cout<<r.name<<"\t"<<cat.sources.at(r.source).path.filename().string()<<"\t"<<r.offset<<"\t"<<r.bytes<<"\n";
    }
    std::cout<<"Indexed "<<cat.records.size()<<" records, "<<cat.archives<<" resource groups from "<<cat.sources.size()<<" files\n";
    for(unsigned i=0;i<counts.size();++i) if(counts[i]) std::cout<<KindName(Kind(i))<<" "<<counts[i]<<"\n";
    ActorTable table;
    const ActorInfo* owner=nullptr;
    if(actors || !type.empty()) {
      table=InspectActors(cat);
      std::map<std::string,size_t> counts;
      size_t found=0;
      for(const auto& a:table.entries) ++counts[a.type];
      std::cout<<"\nActors "<<table.entries.size()<<", classes "<<counts.size()
               <<", unreadable parameters "<<table.skipped<<"\n";
      if(actors) for(const auto& [key,n]:counts) std::cout<<"  "<<key<<" "<<n<<"\n";
      if(!type.empty()) {
        type=lower(type);
        for(const auto& a:table.entries) {
          if(lower(a.type)!=type) continue;
          ++found;
          if(a.Player() && std::any_of(a.models.begin(),a.models.end(),[&](const ModelRef& m) {
            return lower(m.name)==lower(model);
          })) owner=table.Player(a.type);
          if(a.fixed_equipment) {
            std::cout<<"  Fixed loadout "<<a.type<<" at "<<a.offset;
            for(const auto& w:a.equipment) std::cout<<" "<<w;
            std::cout<<"\n";
          } else std::cout<<Describe(a);
        }
        if(!found) throw std::runtime_error("class name was not found");
      }
    }
    if(!model.empty()) {
      const auto* rec=cat.Find(model);
      if(!rec || rec->kind!=Kind::Model) throw std::runtime_error("model name was not found");
      const auto report=InspectBundle(cat,*rec,{},owner);
      std::cout<<"\nSource "<<cat.sources.at(rec->source).path.filename().string()
               <<", resource group at "<<rec->group<<", "<<rec->stored<<" bytes stored\n"
               <<Describe(report);
      if(model_layout) {
        for(size_t i=0;i<report.model.parts.size();++i) {
          const auto& part=report.model.parts[i];
          std::cout<<"  Mesh "<<i<<" "<<part.name<<" material="<<part.material
                   <<" vertices="<<part.vertices<<" indices="<<part.indices
                   <<" stride="<<part.stride<<"\n";
          for(const auto& field:part.layout)
            std::cout<<"    "<<field.semantic<<" channel="<<field.channel
                     <<" format="<<field.format<<" offset="<<field.offset<<"\n";
        }
      }
      if(model_bones) for(size_t i=0;i<report.model.bones.size();++i)
        std::cout<<"  Model bone "<<i<<" "<<report.model.bones[i]<<"\n";
      if(model_bones && owner) for(const auto& [attachment,bone]:owner->attachment_targets)
        std::cout<<"  Attachment "<<attachment<<" -> "<<bone<<"\n";
      if(motion_clips && !report.motion.empty()) {
        const auto* motion=cat.Find(report.motion);
        if(!motion) throw std::runtime_error("matched model motion was not found");
        const auto clips=InspectMotion(cat.Read(*motion));
        for(const auto& clip:clips.clips)
          std::cout<<"  Motion clip "<<clip.name<<" frames="<<clip.frames<<" duration="<<clip.seconds<<"\n";
      }
      if(owner) {
        std::set<std::string> variants;
        for(const auto& ref:owner->models) if(ref.resolved) variants.insert(ref.name);
        const auto stem=rec->name.substr(0,rec->name.find_last_of('.'));
        const auto high=stem+"_High.mdb";
        if(cat.Find(high)) variants.insert(high);
        for(const auto& v:variants) {
          if(lower(v)==lower(rec->name)) continue;
          auto* variant=cat.Find(v);
          if(!variant || variant->kind!=Kind::Model) continue;
          const auto data=cat.Read(*variant);
          const auto alt=InspectModel(data);
          std::cout<<"  "<<v<<": "<<alt.vertices<<" vertices, "<<alt.triangles<<" triangles, "
                   <<alt.bones.size()<<" bones";
          if(data.size()==rec->bytes && data==cat.Read(*rec)) std::cout<<" (identical decoded data)";
          std::cout<<"\n";
        }
      }
    }
    if(weapons) {
      auto t=ReadWingWeapons(cat);
      std::cout<<"\nWeapon definitions "<<t.records<<", player entries "<<t.items.size()<<"/"<<t.expected
               <<", ambiguous "<<t.ambiguous<<", revision "<<t.version<<"\n";
      std::set<std::string> found,missing;
      std::map<std::string,size_t> flashes,textures;
      size_t explosive=0;
      for(const auto& item:t.items) {
        if(!item.muzzle.empty()) ++flashes[item.muzzle];
        if(!item.muzzle_texture.empty()) ++textures[item.muzzle_texture];
        if(item.explosion>0) ++explosive;
        const auto* mesh=cat.Find(item.model);
        if(mesh && mesh->kind==Kind::Model) found.insert(item.model);
        else missing.insert(item.model);
      }
      std::cout<<found.size()<<" distinct weapon models, "<<missing.size()<<" unresolved\n";
      for(const auto& name:missing) std::cout<<"  Missing: "<<name<<"\n";
      std::cout<<explosive<<" player weapons with an explosion radius\n";
      for(const auto& [key,n]:flashes) std::cout<<"  Muzzle effect "<<key<<", "<<n<<" references\n";
      for(const auto& [key,n]:textures) {
        const auto* texture=cat.Find(key);
        std::cout<<"  "<<key<<", "<<n<<" references";
        if(texture && texture->kind==Kind::Texture) {
          const auto image=cat.Read(*texture);
          if(image.size()>=128 && Word(image,0)==0x20534444 && Word(image,4)==124)
            std::cout<<", "<<Word(image,16)<<"x"<<Word(image,12)<<" DDS at "<<texture->offset;
          else std::cout<<" [invalid texture header]";
        } else std::cout<<" [unresolved]";
        std::cout<<"\n";
      }
      if(equipment) {
        std::cout<<"\nID\tLevel\tWeapon\tModel\tCapacity\tProjectiles\tDamage\tEnergy %\tReload ticks\tExplosion radius\n";
        for(const auto& w:t.items) {
          std::cout<<w.id<<'\t'<<w.level<<'\t'<<w.name<<'\t'<<w.model<<'\t'<<w.capacity<<'\t'
                   <<w.shots<<'\t'<<w.damage<<'\t'<<w.energy<<'\t'<<w.reload_ticks<<'\t'<<w.explosion<<'\n';
        }
      }
    }
    if(maps) std::cout<<"\n"<<Describe(InspectMaps(cat));
    if(shaders) {
      const auto s=InspectShaders(cat);
      std::cout<<"\nShader groups "<<s.groups<<", DXBC programs "<<s.programs
               <<", unrecognized data "<<s.invalid<<"\n";
      constexpr const char* stages[]={"pixel","vertex","geometry","hull","domain","compute"};
      for(const auto& [id,n]:s.stages) if(id<std::size(stages)) std::cout<<"  "<<stages[id]<<" "<<n<<"\n";
      for(const auto& [name,n]:s.passes) std::cout<<"  "<<name<<" "<<n<<"\n";
    }
  } catch(const std::exception& e) { std::cerr<<"Index failed: "<<e.what()<<"\n"; return 1; }
}
