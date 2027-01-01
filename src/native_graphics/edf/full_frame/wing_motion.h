#pragma once
#include "../../../wing_diver.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace edf::native {
struct WingSkinVertex {
  std::array<float,4> weights{};
  std::array<uint8_t,4> joints{};
};
class WingMotion {
 public:
  explicit WingMotion(const wing::ModelAsset& asset);
  struct ClipSummary { std::string name; uint32_t frames=0; float seconds=0; };
  const std::vector<ClipSummary>& clips() const { return summaries_; }
  // Returns false on a missing or malformed pose. Caller keeps the original
  // archive bind-pose mesh in that case.
  bool Skin(uint32_t clip,float seconds,const std::vector<WingSkinVertex>& skin,
            const std::vector<std::array<float,8>>& bind_vertices,
            std::vector<std::array<float,8>>& output,
            std::vector<std::array<float,16>>* bone_world=nullptr) const;
 private:
  using Matrix=std::array<float,16>;
  struct Bone {int parent=-1;Matrix local{},invbind{};};
  struct Point {bool keyed=false;uint16_t count=0;std::array<float,3> base{},speed{};std::vector<std::array<uint16_t,3>> values;};
  struct Track {int bone=-1,position=-1,rotation=-1,scale=-1;};
  struct Clip {uint32_t frames=0;float seconds=0;std::vector<Track> tracks;};
  std::vector<Bone> bones_;
  std::vector<Point> points_;
  std::vector<Clip> actions_;
  std::vector<ClipSummary> summaries_;
  std::array<float,3> Sample(int point,uint32_t frame,std::array<float,3> fallback) const;
};
}
