#pragma once
#include "local_catalog.h"
#include <map>
#include <set>
#include <stop_token>

namespace edf::content {
// Resource views use offsets or indices into the caller's immutable record.
// No addresses, script data, or GPU objects are imported from another game.
struct VertexField {
  std::string semantic;
  uint32_t channel=0, format=0, offset=0;
};
struct PartInfo {
  std::string name;
  uint32_t material=0, vertices=0, indices=0;
  size_t vertex_data=0,index_data=0;
  unsigned stride=0;
  std::vector<VertexField> layout;
};
struct ModelInfo {
  uint32_t version=0, objects=0;
  size_t vertices=0, triangles=0;
  std::vector<std::string> bones, textures, shaders;
  std::vector<PartInfo> parts;
};
struct ClipInfo {
  std::string name;
  uint32_t frames=0,channels=0;
  float seconds=0;
};
struct MotionInfo {
  uint32_t version=0,tracks=0;
  std::vector<std::string> bones;
  std::vector<ClipInfo> clips;
};
struct RigMatch {
  std::vector<std::string> model_only, motion_only;
  size_t shared=0;
};
struct PlacedObjects {
  // Game route, shape, camera and spawn tables, in their original order.
  std::array<size_t,4> groups{},entries{};
};
struct MapIndex {
  std::map<std::string,size_t> members;
  std::array<size_t,4> groups{},entries{};
  size_t archives=0,levels=0,placement_files=0,inside=0,rejected=0;
};
struct Shaders {
  size_t groups=0,programs=0,invalid=0;
  std::map<std::string,size_t> passes;
  std::map<uint32_t,size_t> stages;
};
struct ModelRef {
  std::string bundle,name;
  float distance=0;
  bool resolved=false;
};
struct ActorInfo {
  uint64_t offset=0;
  uint32_t source=0;
  std::string type,motion,booster;
  std::vector<ModelRef> models;
  std::vector<std::string> equipment,streamers,actions,appeals;
  std::map<std::string,std::string> attachment_targets;
  size_t slots=0,bindings=0,gestures=0;
  float durability=0;
  bool fixed_equipment=false;
  bool Player() const { return slots && !fixed_equipment; }
};
struct ActorTable {
  std::vector<ActorInfo> entries;
  size_t skipped=0;
  const ActorInfo* Player(std::string_view type) const;
};
struct AssetReport {
  std::string name;
  uint64_t offset=0,group=0;
  uint32_t source=0,stored=0,decoded=0;
  ModelInfo model;
  size_t linked_textures=0;
  size_t animation_sets=0, clips=0, best_clips=0, skipped=0;
  size_t actions=0,bound_actions=0,appeals=0,bound_appeals=0;
  size_t attachments=0,found_attachments=0;
  std::string motion;
  RigMatch match;
  std::set<std::string> unmatched_gestures;
  std::map<size_t,size_t> coverage;
};

std::optional<ActorInfo> InspectActor(Bytes bytes);
ActorTable InspectActors(const Catalog& catalog,std::stop_token stop={});
std::string Describe(const ActorInfo& actor);
ModelInfo InspectModel(Bytes bytes);
MotionInfo InspectMotion(Bytes bytes);
RigMatch Compare(const ModelInfo& model,const MotionInfo& motion);
AssetReport InspectBundle(const Catalog& catalog,const Record& primary,std::stop_token stop={},
                          const ActorInfo* actor=nullptr);
PlacedObjects InspectPlacements(Bytes b);
void InspectMap(Bytes b,MapIndex& index);
MapIndex InspectMaps(const Catalog& catalog,std::stop_token stop={});
std::string Describe(const MapIndex& index);
Shaders InspectShaders(const Catalog& catalog,std::stop_token stop={});
std::string Describe(const AssetReport& report);
} // namespace edf::content
