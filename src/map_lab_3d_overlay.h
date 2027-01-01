// In-game Map Lab placement panel. The world behind it is the actual game render.
#pragma once
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/imgui_drawer.h>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include "console/console.h"
#include "native_frontend.h"
#include <functional>

namespace edf {
class MapLab3DOverlay final : public rex::ui::ImGuiDialog {
 public:
  MapLab3DOverlay(rex::ui::ImGuiDrawer* drawer, std::filesystem::path draft,
                  std::function<void()> toggle = {}, std::function<int()> session = {})
      : ImGuiDialog(drawer), draft_(std::move(draft)), toggle_(std::move(toggle)), session_(std::move(session)) {}
  void SetOpen(bool open) { open_ = open; }
  bool open() const { return open_; }

 protected:
  void OnDraw(ImGuiIO& io) override {
    using front::Deployment;
    const auto status=console::Service::Get().status();
    const int role=session_?session_():0;
    if(sandbox_ && (!status.in_mission || console::CurrentMissionId()!=202)) {
      sandbox_=false;
      feedback_.clear();
    }
    if (front::next_deployment.load() != Deployment::kNormal && status.in_mission) {
      const auto mode = front::next_deployment.exchange(Deployment::kNormal);
      if(mode==Deployment::kSandbox) {
        if(console::CurrentMissionId()==202) {
          sandbox_=true;
          feedback_="Proving Ground ready. Use the avenue for flight tests.";
          // The range uses the disc's actors. The host alone queues a shared
          // vehicle. Its guest receives the same creation via the room.
          if(role!=2) console::Service::Get().Submit(
            "requiremission M202; place tank 448 0 -132 -90; mark proving-ground-ready", "proving-ground");
          if(!role) console::Service::Get().Submit(
            "requiremission M202; place bike 446 0 -116 -90; place helicopter 408 0 -128 -90",
            "proving-ground");
        } else {
          feedback_="Proving Ground uses Arrival (mission 1). No objects added.";
          if(!open_ && toggle_) toggle_();
        }
      }
      if (mode == Deployment::kEdit && !open_ && toggle_) toggle_();
      if (mode == Deployment::kCityAmbush) {
        if (console::CurrentMissionId() == 202) {
          // Stagger the city reinforcements on the simulation clock.
          console::Service::Get().Submit(
              "wait 3s; spawn ant 8 340 0 -150 10; wait 7s; spawn ant 8 320 0 -80 12; "
              "wait 8s; spawn spider 4 380 0 -220 15; wait 12s; spawn ufo 2 280 70 -150 25",
              "city-ambush");
        } else {
          feedback_ = "City Ambush needs Mission 1, Arrival. No waves were added.";
          if (!open_ && toggle_) toggle_();
        }
      }
    }
    if (!open_) return;
    constexpr std::array<const char*, 5> assets = {"rock", "tank", "soldier", "helicopter", "bike"};
    const auto pad=std::min(20.f,io.DisplaySize.y*.03f);
    const auto width=std::min(350.f,io.DisplaySize.x*.46f);
    const auto max_height=std::max(80.f,io.DisplaySize.y-2*pad);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x-pad,pad),ImGuiCond_Always,ImVec2(1,0));
    ImGui::SetNextWindowSize(ImVec2(width,0),ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width,0),ImVec2(width,max_height));
    ImGui::SetNextWindowBgAlpha(0.9f);
    ImGui::Begin("Map Lab 3D##editor", nullptr,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings);
    if(sandbox_) Range(role);
    else ImGui::TextWrapped("Map objects are placed into the live mission.");
    ImGui::TextWrapped("Press F3 to move. Reopen to place ahead of the camera.");
    ImGui::Separator();
    ImGui::Combo("Object", &asset_, assets.data(), static_cast<int>(assets.size()));
    ImGui::SliderFloat("Distance", &distance_, 2.0f, 100.0f, "%.0f m");
    ImGui::SliderFloat("Side", &offset_, -50.f, 50.f, "%+.1f m");
    ImGui::SliderFloat("Turn", &angle_, -180.f, 180.f, "%+.0f deg");
    if(ImGui::Button("Reset placement")) { distance_=15.f; offset_=angle_=0; }
    const bool shared=asset_==1;
    if(role && !shared) ImGui::TextWrapped("This object is local to your PC.");
    if(role==2 && shared) ImGui::TextWrapped("Your host places shared tanks.");
    ImGui::BeginDisabled(!status.in_mission || (role==2 && shared));
    if (ImGui::Button("Place in 3D view", ImVec2(-1, 38))) {
      char command[96];
      std::snprintf(command,sizeof(command),"placeview %s %.2f %.2f %.2f",assets[asset_],distance_,angle_,offset_);
      console::Service::Get().Submit(command, "map-lab-3d");
    }
    ImGui::EndDisabled();
    if (!status.in_mission) ImGui::TextDisabled("Start a mission to place objects.");
    std::vector<console::OutputLine> output;
    output_generation_ = console::Service::Get().CopyOutput(output_generation_, output, 20);
    for (const auto& line : output)
      if (line.text.find("placeview") != std::string::npos ||
          (sandbox_ && (line.text.starts_with("spawn ") || line.text.starts_with("destroy:") ||
                         line.text.starts_with("killall:") || line.text.starts_with("place ") ||
                         line.text.starts_with("ammo:") || line.text.starts_with("Co-op:"))))
        feedback_=line.text;
    if (!feedback_.empty()) ImGui::TextWrapped("%s", feedback_.c_str());
    ImGui::TextWrapped("Saved placements: %s", draft_.string().c_str());
    ImGui::End();
  }

 private:
  void Range(int role) {
    ImGui::TextColored(ImVec4(.36f,.92f,.8f,1.f),"PROVING GROUND    /    MAP 01");
    ImGui::TextWrapped("Arrival remains active. The firing lane runs down the avenue. Wave controls affect added enemies only.");
    auto action=[&](const char* label,const char* command) {
      if(ImGui::Button(label,ImVec2(-1,29))) {
        console::Service::Get().Submit(std::string("requiremission M202; ")+command,"proving-ground");
        feedback_=std::string(label)+" requested";
      }
    };
    if(role==2) ImGui::TextWrapped("Your host manages practice waves and demolition.");
    ImGui::BeginDisabled(role==2);
    action("Ground targets   /   6 ants","spawn ant 6 365 0 -124 9");
    action("Climbing targets   /   4 spiders","spawn spider 4 350 0 -162 12");
    action("Air targets   /   2 UFOs","spawn ufo 2 330 52 -124 24");
    action("Clear practice enemies","killall spawned remove");
    action("Demolish nearby buildings","destroy radius 65; wait 0.5s; effects 8 15 8 4");
    ImGui::EndDisabled();
    if(!role) {
      action("Return to firing line","teleport 456.85 0.6 -123.94");
      action("Refill weapons","ammo refill");
    }
    ImGui::Separator();
  }
  bool sandbox_=false;
  std::filesystem::path draft_;
  std::function<void()> toggle_;
  std::function<int()> session_;
  bool open_ = false;
  int asset_ = 0;
  float distance_=15.f, offset_=0, angle_=0;
  uint64_t output_generation_ = 0;
  std::string feedback_;
};
}  // namespace edf
