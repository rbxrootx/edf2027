#include "wing_diver.h"
#include "content/scene_data.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <algorithm>
#include <charconv>
#include <mutex>
#include <utility>

REXCVAR_DEFINE_STRING(edf41_root,"","EDF2027/Content","EDF 4.1 install directory or Root.cpk, read only");
REXCVAR_DEFINE_STRING(edf_wing_primary,"0","EDF2027/Gameplay","Wing Diver primary equipment ID, 0 for default");
REXCVAR_DEFINE_STRING(edf_wing_secondary,"0","EDF2027/Gameplay","Wing Diver secondary equipment ID, 0 for default");

namespace edf::wing {
namespace {
using List=std::vector<WeaponInfo>;
struct Inventory {
  std::mutex mutex;
  std::shared_ptr<const List> list=std::make_shared<List>(content::StarterWeapons());
  LoadoutIds local{}, remote{}, wanted{};
  std::shared_ptr<const content::Catalog> archive;
  std::shared_ptr<const content::AssetReport> model;
  std::shared_ptr<const ModelAsset> model_asset;
  uint32_t version=0;
  bool loading=false;
};
Inventory& Items() {
  static Inventory instance;
  return instance;
}
uint32_t ParseId(std::string_view s) {
  uint32_t id=0;
  const auto r=std::from_chars(s.data(),s.data()+s.size(),id);
  return r.ec==std::errc{} && r.ptr==s.data()+s.size()?id:0;
}
const WeaponInfo* Find(const List& list,uint32_t id) {
  for(const auto& w:list) if(w.id==id) return &w;
  return nullptr;
}
LoadoutIds Validate(const List& list,LoadoutIds ids) {
  for(size_t i=0;i<ids.size();++i)
    if(ids[i]==DefaultEquipment()[i] || !Find(list,ids[i])) ids[i]=0;
  return ids;
}
LoadoutIds Resolve(LoadoutIds ids) {
  for(size_t i=0;i<ids.size();++i) if(!ids[i]) ids[i]=DefaultEquipment()[i];
  return ids;
}
}

std::jthread StartArsenal() {
  const std::string path=REXCVAR_GET(edf41_root);
  auto& inv=Items();
  {
    std::lock_guard l(inv.mutex);
    inv.wanted={ParseId(REXCVAR_GET(edf_wing_primary)),ParseId(REXCVAR_GET(edf_wing_secondary))};
    inv.loading=!path.empty();
  }
  if(path.empty()) return {};
  return std::jthread([path](std::stop_token stop) {
    auto& inv=Items();
    try {
      auto source=std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()),path.size()));
      if(std::filesystem::is_directory(source)) source/="Root.cpk";
      auto archive=std::make_shared<content::Catalog>();
      archive->Mount(source);
      auto stats=content::ReadWingWeapons(*archive,stop);
      if(!stop.stop_requested()) {
        if(stats.items.empty() || stats.items.size()!=stats.expected || stats.ambiguous)
          throw std::runtime_error("incomplete Wing Diver equipment table");
        for(const auto& starter:content::StarterWeapons()) {
          const auto* found=Find(stats.items,starter.id);
          if(!found || content::ArsenalFingerprint({found,1})!=content::ArsenalFingerprint({&starter,1}))
            throw std::runtime_error("incompatible starting equipment");
        }
        auto list=std::make_shared<List>(std::move(stats.items));
        const auto count=list->size();
        {
          std::lock_guard l(inv.mutex);
          inv.archive=archive;
          inv.version=stats.version;
          inv.list=std::move(list);
          inv.local=Validate(*inv.list,inv.wanted);
        }
        REXLOG_INFO("Wing armory: matched {} of {} player equipment rows from {} definitions (version {:08X})",
                    count,stats.expected,stats.records,stats.version);
        // Resolve model and motion records by name, independent of equipment
        // validity. An unreadable model must not disable the pilot's weapons.
        try {
          const auto actors=content::InspectActors(*archive,stop);
          const auto* player=actors.Player("PaleWing");
          if(!player || player->models.empty()) throw std::runtime_error("no unique player model");
          const auto& models=player->models;
          const auto found=std::count_if(models.begin(),models.end(),[](const auto& m){ return m.resolved; });
          REXLOG_INFO("Wing player: SGO at {} links {}/{} model levels, {}, {} bindings, {} gesture bindings, "
                      "booster {} with {} streamers",player->offset,found,models.size(),player->motion,
                      player->bindings,player->gestures,player->booster,player->streamers.size());
          const auto* record=archive->Find(models.front().name);
          if(!record || record->kind!=content::Kind::Model) throw std::runtime_error("missing primary MDB");
          if(!stop.stop_requested()) {
            auto report=std::make_shared<content::AssetReport>(content::InspectBundle(*archive,*record,stop,player));
            if(!stop.stop_requested()) {
              auto asset=std::make_shared<ModelAsset>();
              asset->bytes=archive->Read(*record);
              asset->layout=content::InspectModel(asset->bytes);
              if(!report->motion.empty()) {
                const auto* motion=archive->Find(report->motion);
                if(!motion || (motion->kind!=content::Kind::Motion && motion->kind!=content::Kind::Animation))
                  throw std::runtime_error("matched Wing motion record disappeared");
                asset->motion_bytes=archive->Read(*motion);
                if(content::InspectMotion(asset->motion_bytes).clips.size()!=report->best_clips)
                  throw std::runtime_error("Wing motion clip count changed");
              }
              asset->textures.reserve(asset->layout.textures.size());
              size_t loaded_textures=0;
              auto same_name=[](std::string_view a,std::string_view b) {
                if(a.size()!=b.size()) return false;
                for(size_t i=0;i<a.size();++i) {
                  auto lower=[](unsigned char ch) { return ch>='A' && ch<='Z'?ch+('a'-'A'):ch; };
                  if(lower(a[i])!=lower(b[i])) return false;
                }
                return true;
              };
              for(const auto& name:asset->layout.textures) {
                auto found=std::find_if(archive->records.begin(),archive->records.end(),[&](const auto& entry) {
                  return entry.source==record->source && entry.group==record->group &&
                         entry.kind==content::Kind::Texture && same_name(entry.name,name);
                });
                std::vector<uint8_t> image;
                if(found!=archive->records.end()) {
                  image=archive->Read(*found);
                  if(image.size()<128 || image[0]!='D' || image[1]!='D' || image[2]!='S' || image[3]!=' ')
                    throw std::runtime_error("invalid Wing texture DDS");
                  ++loaded_textures;
                }
                asset->textures.push_back(std::move(image));
              }
              REXLOG_INFO("Wing archive: {} ({} meshes, {} vertices, {} triangles, {} bones, {}/{} textures). "
                          "Motion index: {} sets, best {} clips, {} shared bones. Runtime mesh bytes loaded: {}, motion: {}, DDS: {}/{}.",
                          report->name,report->model.parts.size(),report->model.vertices,report->model.triangles,
                          report->model.bones.size(),report->linked_textures,report->model.textures.size(),
                          report->animation_sets,report->best_clips,report->match.shared,asset->bytes.size(),asset->motion_bytes.size(),
                          loaded_textures,asset->textures.size());
              REXLOG_INFO("Wing binding check: {}/{} named actions, {}/{} gesture matches, {}/{} attachment bones",
                          report->bound_actions,report->actions,report->bound_appeals,report->appeals,
                          report->found_attachments,report->attachments);
              std::lock_guard lock(inv.mutex);
              inv.model=std::move(report);
              inv.model_asset=std::move(asset);
            }
          }
        } catch(const std::exception& e) {
          if(!stop.stop_requested()) REXLOG_WARN("Wing model index unavailable: {}",e.what());
        }
      }
    } catch(const std::exception& e) {
      REXLOG_WARN("Wing armory: {}. Using starter equipment.",e.what());
    }
    std::lock_guard l(inv.mutex);
    inv.loading=false;
  });
}
std::shared_ptr<const ModelAsset> LoadedModel() {
  auto& inv=Items(); std::lock_guard lock(inv.mutex);
  return inv.model_asset;
}
std::shared_ptr<const content::Catalog> MountedCatalog() {
  auto& inv=Items(); std::lock_guard lock(inv.mutex);
  return inv.archive;
}
std::shared_ptr<const List> Arsenal() {
  auto& inv=Items(); std::lock_guard l(inv.mutex);
  return inv.list;
}
bool Loading() {
  auto& inv=Items(); std::lock_guard l(inv.mutex); return inv.loading;
}
uint32_t ArsenalVersion() {
  auto& inv=Items(); std::lock_guard l(inv.mutex); return inv.version;
}
std::string_view CategoryName(unsigned index) {
  static constexpr std::string_view labels[]={"Short Range","Laser","Lightning","Particle Cannon",
      "Sniper","Explosive","Homing","Special"};
  return index<std::size(labels)?labels[index]:std::string_view{};
}
LoadoutIds Equipped() {
  auto& inv=Items(); std::lock_guard l(inv.mutex); return inv.local;
}
LoadoutIds DisplayedEquipment() { return Resolve(Equipped()); }
bool Equip(unsigned slot,uint32_t id) {
  if(slot>1 || ReadHud().active) return false;
  auto& inv=Items();
  {
    std::lock_guard l(inv.mutex);
    if(inv.loading || (id && !Find(*inv.list,id))) return false;
    if(id==DefaultEquipment()[slot]) id=0;
    inv.local[slot]=inv.wanted[slot]=id;
  }
  rex::cvar::SetFlagByName(slot?"edf_wing_secondary":"edf_wing_primary",std::to_string(id));
  return true;
}
void EquipRemote(LoadoutIds ids) {
  auto& inv=Items(); std::lock_guard l(inv.mutex);
  inv.remote=Validate(*inv.list,ids);
}
std::array<WeaponInfo,2> Deployment(unsigned seat) {
  auto& inv=Items(); std::lock_guard l(inv.mutex);
  const auto ids=Resolve(seat?inv.remote:inv.local);
  return {*Find(*inv.list,ids[0]),*Find(*inv.list,ids[1])};
}
std::string WeaponName(unsigned slot) {
  if(slot>1) return {};
  auto& inv=Items(); std::lock_guard l(inv.mutex);
  return Find(*inv.list,Resolve(inv.local)[slot])->name;
}
} // namespace edf::wing
