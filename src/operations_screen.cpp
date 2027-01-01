// In-engine presentation for the retail window graph and the new operations
// pages. No native widgets, extra window, input focus or game pause.
#include "operations_screen.h"
#include "frontend_art.h"
#include "menu_ui.h"
#include "native_graphics/native_display_layout.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>
#include <imgui.h>
#include <algorithm>
#include <atomic>
#include <format>
#include <limits>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <mutex>
#include <cstdlib>
#include <string_view>

namespace edf::front {
namespace {
using Clock = std::chrono::steady_clock;
using Texture = std::unique_ptr<rex::ui::ImmediateTexture>;
constexpr size_t kCount=size_t(Backdrop::kCount);
enum Atlas : size_t { kLogo=kCount, kWindow, kPlate, kEnergy, kScanner, kWeapons, kSpecial, kPreview, kAtlasSize };
struct Gallery {
  std::array<Image,kAtlasSize> images;
  std::unique_ptr<CampaignArt> campaign;
};

struct Frames {
  std::mutex mutex;
  Screen view;
  std::future<Gallery> art;
  std::atomic<int64_t> drawn{0};
};
Frames& State() { static Frames frames; return frames; }
int64_t Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

constexpr auto kWhite=IM_COL32(249,249,246,255);
constexpr auto kLight=IM_COL32(204,216,227,255);
constexpr auto kAmber=IM_COL32(255,193,57,255);
constexpr auto kInk=IM_COL32(14,21,29,255);
constexpr auto kLine=IM_COL32(191,221,244,58);
constexpr auto kGreen=IM_COL32(111,241,190,255);
const bool scripted=std::getenv("EDF_INPUT_SCRIPT")!=nullptr;

// Logical 1280x720 canvas, independently scaled from the scene's internal
// resolution. Use the port's UI triangle batch and existing Inter atlas.
// No toolkit widgets, input focus, secondary window or pause.
struct Canvas {
  ImDrawList* draw=ImGui::GetBackgroundDrawList();
  ImVec2 size=ImGui::GetIO().DisplaySize;
  float unit=std::min(size.x/1280.f,size.y/720.f);
  float left=(size.x-unit*1280.f)*.5f,top=(size.y-unit*720.f)*.5f;
  float scale_x=unit,scale_y=unit;
  void MatchGameHud() {
    if(std::abs(left)<1 && std::abs(top)<1) return;
    if(native::ParseNativeAspectMode(rex::cvar::GetFlagByName("edf_aspect"))==native::NativeAspectMode::Letterbox) return;
    const auto safe=native::ParseNativeHudSafeArea(rex::cvar::GetFlagByName("edf_hud_safe_area"));
    if(safe!=native::NativeHudSafeArea::Full) return;
    // The player explicitly stretched the original HUD. Anchor its armor,
    // weapon and radar replacements to those same nonuniform coordinates.
    left=top=0;
    scale_x=size.x/1280.f;
    scale_y=size.y/720.f;
  }
  ImVec2 Point(float x,float y) const { return {left+x*scale_x,top+y*scale_y}; }
  void Rect(float x,float y,float w,float h,ImU32 color) const {
    draw->AddRectFilled(Point(x,y),Point(x+w,y+h),color);
  }
  void Line(float x,float y,float x2,float y2,ImU32 color,float weight=2) const {
    draw->AddLine(Point(x,y),Point(x2,y2),color,std::max(1.f,weight*unit));
  }
  void Ring(float x,float y,float r,ImU32 color,float weight=2) const {
    if(scale_x==scale_y) draw->AddCircle(Point(x,y),r*unit,color,48,std::max(1.f,weight*unit));
    else {
      std::array<ImVec2,48> path;
      for(unsigned i=0;i<path.size();++i) {
        const float arc=6.2831853f*i/path.size();
        path[i]=Point(x+r*std::cos(arc),y+r*std::sin(arc));
      }
      draw->AddPolyline(path.data(),int(path.size()),color,ImDrawFlags_Closed,std::max(1.f,weight*unit));
    }
  }
  void Stroke(float x,float y,float w,float h,ImU32 color,float weight=1) const {
    draw->AddRect(Point(x,y),Point(x+w,y+h),color,0,0,std::max(1.f,weight*unit));
  }
  void Shade(float x,float y,float w,float h,ImU32 a,ImU32 b,bool across=false) const {
    draw->AddRectFilledMultiColor(Point(x,y),Point(x+w,y+h),a,across?b:a,b,across?a:b);
  }
  void Text(std::string_view text,float x,float y,float height,ImU32 color,
            float max_width=560,bool bold=true,float spacing=0) const {
    if(text.empty()) return;
    auto& fonts=ui::Fonts();
    const auto physical=height*unit*ImGui::GetIO().DisplayFramebufferScale.y;
    auto* font=!fonts.loaded ? ImGui::GetFont() : bold ?
        fonts.semibold[settings::PickBakedSize(ui::MenuFonts::kSemiBoldSizes,physical)] :
        fonts.regular[settings::PickBakedSize(ui::MenuFonts::kRegularSizes,physical)];
    const auto start=Point(x,y);
    const float s=height*unit;
    const auto* begin=text.data();
    const auto* end=begin+text.size();
    // Do not squeeze long server errors or player names into unreadable
    // condensed text. Reserve the last column for a visible ellipsis.
    if(spacing>0) {
      float l=start.x;
      for(auto* p=begin;p<end;++p) {
        draw->AddText(font,s,{std::round(l),std::round(start.y)},color,p,p+1);
        l+=font->CalcTextSizeA(s,FLT_MAX,0,p,p+1).x+spacing*unit;
      }
    } else {
      const char* stop=end;
      const auto width=max_width*unit;
      font->CalcTextSizeA(s,width,0,begin,end,&stop);
      if(stop<end) {
        auto remain=width-font->CalcTextSizeA(s,FLT_MAX,0,"...").x;
        auto used=font->CalcTextSizeA(s,remain,0,begin,end,&stop);
        draw->AddText(font,s,{start.x+used.x,start.y},color,"...");
      }
      draw->AddText(font,s,{std::round(start.x),std::round(start.y)},color,begin,stop);
    }
  }
  void Paragraph(std::string_view text,float x,float y,float height,ImU32 color,
                 float width,unsigned lines,float advance=0) const {
    if(text.empty() || !lines) return;
    auto& fonts=ui::Fonts();
    auto* font=!fonts.loaded?ImGui::GetFont():fonts.regular[settings::PickBakedSize(
      ui::MenuFonts::kRegularSizes,height*unit*ImGui::GetIO().DisplayFramebufferScale.y)];
    for(unsigned i=0;i<lines && !text.empty();++i) {
      const char* end=text.data()+text.size();
      const char* stop=end;
      font->CalcTextSizeA(height*unit,width*unit,0,text.data(),end,&stop);
      size_t used=stop-text.data();
      if(stop==end || i+1==lines || !used) {Text(text,x,y,height,color,width,false);break;}
      if(auto space=text.rfind(' ',used);space!=std::string_view::npos && space) used=space;
      Text(text.substr(0,used),x,y,height,color,width,false);
      text.remove_prefix(used);
      while(!text.empty() && text.front()==' ') text.remove_prefix(1);
      y+=advance?advance:height*1.22f;
    }
  }
  void Symbol(Icon symbol,float x,float y,ImU32 c) const {
    auto line=[&](float a,float b,float d,float e){Line(x+a,y+b,x+d,y+e,c,2.15f);};
    auto circle=[&](float a,float b,float r){Ring(x+a,y+b,r,c,2.15f);};
    auto rect=[&](float a,float b,float d,float e){
      draw->AddRect(Point(x+a,y+b),Point(x+d,y+e),c,1.5f*unit,0,2*unit);};
    const auto person=[&](float a,float b) {
      circle(a,b-5,4); line(a-7,b+8,a-7,b+6);line(a+7,b+8,a+7,b+6);
      line(a-7,b+6,a-4,b+3);line(a+7,b+6,a+4,b+3);line(a-4,b+3,a+4,b+3);
    };
    switch(symbol) {
      case Icon::kTrooper:
        line(-11,-5,0,1);line(0,1,11,-5);line(-11,1,0,7);line(0,7,11,1);
        line(-11,7,0,13);line(0,13,11,7);circle(0,-7,3);break;
      case Icon::kWings:
        for(float sign:{-1.f,1.f}) {
          line(0,9,sign*5,-5);line(sign*5,-5,sign*14,-10);
          line(sign*14,-10,sign*10,0);line(sign*10,0,0,9);
          line(sign*3,4,sign*9,-4);
        }
        break;
      case Icon::kStorage:
        rect(-10,-10,10,10);rect(-6,1,6,10);line(-4,-10,-4,-4);line(-4,-4,5,-4);break;
      case Icon::kGear:
        circle(0,0,4); circle(0,0,10);
        for(int i=0;i<8;++i) {
          const float a=i*.78539816f;
          line(std::sin(a)*9,std::cos(a)*9,std::sin(a)*13,std::cos(a)*13);
        }
        break;
      case Icon::kMedal:
        circle(0,4,6);line(-2,-2,-9,-11);line(-9,-11,9,-11);line(9,-11,2,-2);break;
      case Icon::kWeapon:
        line(-13,-4,5,-4);line(-13,-4,-13,0);line(-13,0,-5,0);line(-5,0,-8,9);
        line(-8,9,-3,9);line(-3,9,0,0);line(0,0,6,0);line(6,0,6,-4);line(6,-2,14,-2);
        line(-5,-8,2,-8);line(-2,-4,-2,-8);line(2,0,5,6);break;
      case Icon::kAim:
        circle(0,0,10);line(-14,0,-6,0);line(6,0,14,0);line(0,-14,0,-6);
        line(0,6,0,14);draw->AddCircleFilled(Point(x,y),2*unit,c);break;
      case Icon::kSquad:
        person(-4,1);circle(7,-6,3);line(6,1,10,2);line(10,2,13,5);line(13,5,13,9);break;
      case Icon::kMap:
        for(int i=-5;i<=5;i+=5) { line(-12,i,0,i+6);line(0,i+6,12,i); }
        line(-12,-5,0,-11);line(0,-11,12,-5);break;
      case Icon::kGlobe:
        circle(0,0,11);line(-10,0,10,0);draw->AddEllipse(Point(x,y),{5*unit,11*unit},c,0,24,2*unit);break;
      case Icon::kDisplay:
        rect(-12,-9,12,6);line(0,6,0,10);line(-6,10,6,10);break;
      case Icon::kPlus:
        circle(0,0,11);line(-6,0,6,0);line(0,-6,0,6);break;
      case Icon::kSplit:
        rect(-12,-9,12,9);line(0,-9,0,9);break;
      case Icon::kCopy:
        rect(-6,-6,9,11);line(-10,6,-10,-10);line(-10,-10,4,-10);break;
      case Icon::kCheck:
        line(-9,0,-3,6);line(-3,6,10,-7);break;
      case Icon::kLeave: case Icon::kArrow:
        if(symbol==Icon::kLeave) {line(-7,-10,-12,-10);line(-12,-10,-12,10);line(-12,10,-7,10);}
        line(-7,0,11,0);line(3,-8,11,0);line(3,8,11,0);break;
    }
  }
};
class OperationsScreen final : public rex::ui::ImGuiDialog {
 public:
  OperationsScreen(rex::ui::ImGuiDrawer* drawer,rex::ui::ImmediateDrawer& backend)
      : ImGuiDialog(drawer), backend_(backend) { installed=true; }
  ~OperationsScreen() override { installed=false; }

 private:
  rex::ui::ImmediateDrawer& backend_;
  std::array<Texture,kAtlasSize> textures_;
  std::array<float,kAtlasSize> ratios_{};
  Page page_=Page::kPlay;
  Backdrop art_{},old_{};
  float selection_=0,fade_=1,pan_=0,slide_=0;
  int64_t last_=0;
  bool ready_=false;
  std::unique_ptr<CampaignArt> campaign_;
  unsigned preview_=std::numeric_limits<unsigned>::max();
  float vitality_=1;
  void MissionArt(unsigned index) {
    if(!campaign_ || preview_==index) return;
    preview_=index;
    textures_[kPreview].reset();
    try {
      auto image=campaign_->Preview(index);
      if(image.w && image.h && !image.rgba.empty())
        textures_[kPreview]=backend_.CreateTexture(image.w,image.h,rex::ui::ImmediateTextureFilter::kLinear,false,image.rgba.data());
    } catch(const std::exception& e) {
      REXLOG_WARN("EDF campaign illustration {}: {}",index,e.what());
    }
  }
  void Upload() {
    if(ready_) return;
    auto& frames=State();
    std::future<Gallery> work;
    {
      std::lock_guard lock(frames.mutex);
      if(!frames.art.valid() || frames.art.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
      work=std::move(frames.art);
    }
    ready_=true;
    try {
      auto bundle=work.get();
      campaign_=std::move(bundle.campaign);
      auto& images=bundle.images;
      size_t loaded=0;
      for(size_t i=0;i<images.size();++i) {
        auto& im=images[i];
        if(!im.w || !im.h || im.rgba.empty()) continue;
        ratios_[i]=float(im.w)/im.h;
        textures_[i]=backend_.CreateTexture(im.w,im.h,rex::ui::ImmediateTextureFilter::kLinear,false,im.rgba.data());
        ++loaded;
      }
      REXLOG_INFO("EDF operations: loaded {} original XUI textures",loaded);
    } catch(const std::exception& e) {
      REXLOG_WARN("EDF operations: using a plain backdrop ({})",e.what());
    }
  }
  void Photo(const Canvas& c,Backdrop kind,float opacity) const {
    const auto i=size_t(kind);
    if(i>=kCount || !textures_[i] || opacity<=0) return;
    const float border=(kind==Backdrop::kSquad || kind==Backdrop::kSkyline)?77.f/512.f:25.f/512.f;
    const float ratio=c.size.x/c.size.y;
    const float h=std::min(1-2*border,ratios_[i]/ratio)*.98f;
    const float w=h*ratio/ratios_[i];
    const float left=(1-w)*(.68f+.15f*std::sin(.18f*pan_));
    const auto tint=IM_COL32(255,255,255,int(255*opacity));
    c.draw->AddImage(reinterpret_cast<ImTextureID>(textures_[i].get()),{0,0},c.size,
                     {left,.5f-h*.5f},{left+w,.5f+h*.5f},tint);
  }
  void BackdropImage(const Canvas& c) const {
    c.draw->AddRectFilled({0,0},c.size,IM_COL32(14,31,44,255));
    if(fade_<1) Photo(c,old_,1);
    Photo(c,art_,fade_);
    // Fade the illustration toward the control surface. The diagonal edge
    // follows EDF's leaning wordmark and keeps type off the busy half.
    const float w=c.size.x,h=c.size.y;
    const auto tint=IM_COL32(5,14,22,249), middle=IM_COL32(6,18,28,220);
    const auto clear=IM_COL32(5,14,22,0),bottom=IM_COL32(1,7,13,229);
    const float stop=c.Point(400,0).x,end=std::min(w,c.Point(900,0).x);
    c.draw->AddRectFilledMultiColor({0,0},{stop,h},tint,middle,middle,tint);
    c.draw->AddRectFilledMultiColor({stop,0},{end,h},middle,clear,clear,middle);
    c.draw->AddRectFilledMultiColor({0,0},{w,.23f*h},IM_COL32(3,10,19,124),IM_COL32(3,10,19,124),clear,clear);
    c.draw->AddRectFilledMultiColor({0,.64f*h},{w,h},clear,clear,bottom,bottom);
  }
  bool keyboard_=false;
  std::array<std::string,5> keys_;
  void Hints(bool entering) {
    if(scripted) return;
    for(auto key:{ImGuiKey_GamepadFaceDown,ImGuiKey_GamepadFaceRight,ImGuiKey_GamepadDpadUp,
                  ImGuiKey_GamepadDpadDown,ImGuiKey_GamepadStart,ImGuiKey_GamepadLStickUp,
                  ImGuiKey_GamepadLStickDown}) {
      if(ImGui::IsKeyPressed(key,false)) keyboard_=false;
    }
    bool typing=false;
    for(auto key:{ImGuiKey_Space,ImGuiKey_Enter,ImGuiKey_Backspace,ImGuiKey_UpArrow,
                  ImGuiKey_DownArrow,ImGuiKey_LeftArrow,ImGuiKey_RightArrow,ImGuiKey_Tab})
      typing|=ImGui::IsKeyPressed(key,false);
    if(!entering && !typing) return;
    if(rex::cvar::GetFlagByName("edf_kbm")!="true") {
      keyboard_=false;
      return;
    }
    if(typing) keyboard_=true;
    constexpr const char* commands[]={"kbm_jump","kbm_cancel","kbm_pad_x","kbm_pad_y","kbm_start"};
    for(size_t i=0;i<keys_.size();++i) {
      auto key=rex::cvar::GetFlagByName(commands[i]);
      if(auto comma=key.find(',');comma!=key.npos) key.resize(comma);
      keys_[i]=key=="Return"?"Enter":key;
    }
  }
  void Prompt(const Canvas& c,float x,std::string_view key,std::string_view caption,ImU32 color,float y=667) const {
    const auto& label=keys_[key=="A"?0:key=="B"?1:key=="X"?2:3];
    if(keyboard_ && !label.empty()) {
      const float width=std::clamp(16.f+8.6f*label.size(),30.f,96.f);
      c.Rect(x-12,y-14,width,28,IM_COL32(12,32,47,255));
      c.Stroke(x-12,y-14,width,28,color,1.6f);
      c.Text(label,x-5,y-10,17,kWhite,width-11);
      c.Text(caption,x+width-2,y-12,21,kWhite,145);
      return;
    }
    c.draw->AddCircleFilled(c.Point(x,y),13*c.unit,color,32);
    c.Text(key,x-6,y-10,18,kInk,26);
    c.Text(caption,x+23,y-12,21,kWhite,165);
  }

  void Sprite(const Canvas& c,Atlas slot,float x,float y,float w,float h,float u,float v,float uw,float vh,
              ImU32 tint=IM_COL32_WHITE) const {
    if(!textures_[slot]) return;
    const float tw=slot==kPlate || slot==kLogo?1024.f:slot==kWeapons || slot==kSpecial || slot==kEnergy?256.f:512.f;
    const float th=slot==kPlate?128.f:slot==kLogo || slot==kPreview?256.f:slot==kWeapons?1024.f:512.f;
    c.draw->AddImage(reinterpret_cast<ImTextureID>(textures_[slot].get()),c.Point(x,y),c.Point(x+w,y+h),
                     {u/tw,v/th},{(u+uw)/tw,(v+vh)/th},tint);
  }
  // The brass rails and fasteners are the game's own window_03 and titlebar
  // art. Keep the ends crisp at any width by extending only the centre.
  void Plate(const Canvas& c,float x,float y,std::string_view title) const {
    if(!textures_[kPlate]) {
      c.Text(title,x,y+3,32,kWhite,425); return;
    }
    Sprite(c,kPlate,x-10,y,104,56,0,0,172,94);
    Sprite(c,kPlate,x+94,y,250,56,172,0,260,94);
    Sprite(c,kPlate,x+344,y,104,56,432,0,172,94);
    const float height=title.size()>17?23.f:26.f;
    auto& fonts=ui::Fonts();
    auto* font=!fonts.loaded?ImGui::GetFont():
      fonts.semibold[settings::PickBakedSize(ui::MenuFonts::kSemiBoldSizes,height*c.unit*ImGui::GetIO().DisplayFramebufferScale.y)];
    const float w=font->CalcTextSizeA(height*c.unit,FLT_MAX,0,title.data(),title.data()+title.size()).x/c.unit;
    c.Text(title,x+219-std::min(w,248.f)/2,y+27-height*.62f,height,kWhite,249);
  }
  void Panel(const Canvas& c,float x,float y,float w,float h,bool blue) const {
    c.Rect(x-3,y-3,w+6,h+6,IM_COL32(0,3,8,190));
    c.Shade(x,y,w,h,blue?IM_COL32(15,50,77,239):IM_COL32(52,20,22,242),
                     blue?IM_COL32(4,17,32,243):IM_COL32(15,9,15,249));
    for(float r=4;r<h;r+=5) c.Rect(x,y+r,w,1,blue?IM_COL32(119,202,255,16):IM_COL32(252,136,96,18));
    c.Stroke(x,y,w,h,IM_COL32(167,178,179,126));
    c.Stroke(x+3,y+3,w-6,h-6,IM_COL32(12,13,19,139));
    if(blue) {
      for(float a:{x-1,x+w+1}) {
        const float edge=a==x-1?14.f:-14.f;
        c.Line(a,y-1,a,y+16,kLight,3); c.Line(a,y-1,a+edge,y-1,kLight,3);
        c.Line(a,y+h+1,a,y+h-16,kLight,3); c.Line(a,y+h+1,a+edge,y+h+1,kLight,3);
      }
    } else {
      Sprite(c,kWindow,x-10,y-11,36,42,439,0,56,65);
      Sprite(c,kWindow,x+w-26,y-11,36,42,383,0,56,65);
      Sprite(c,kWindow,x-6,y+h-18,24,24,304,200,34,34);
      Sprite(c,kWindow,x+w-18,y+h-18,24,24,344,200,34,34);
    }
  }
  void Selection(const Canvas& c,float x,float y,float h) const {
    const auto a=c.Point(x,y),b=c.Point(x+458,y),d=c.Point(x+441,y+h),e=c.Point(x,y+h);
    c.draw->AddQuadFilled(a,b,d,e,kAmber);
    c.Shade(x,y,441,h*.44f,IM_COL32(255,240,168,156),IM_COL32(255,244,215,4));
    c.Shade(x,y+h*.6f,441,h*.4f,IM_COL32(255,191,0,0),IM_COL32(227,112,4,120));
    c.Line(x,y,x+458,y,IM_COL32(255,237,185,255),1.6f);
    c.Line(x,y+h,x+440,y+h,IM_COL32(232,142,22,255),1.5f);
    c.Rect(x-6,y,5,h,kWhite);
    Sprite(c,kWindow,x-11,y-1,22,h+2,0,201,22,46);
  }
  // The original weapon sheet is arranged by category, with a separate
  // rocket and missile silhouette. Use the category currently shown by EDF.
  void Weapon(const Canvas& c,std::string_view category,float x,float y,float width,float height) const {
    struct Region { float u,v,w,h; };
    static constexpr Region regions[]={
      {1,1,243,64},{1,463,243,69},{1,536,242,67},{1,144,242,58},
      {1,208,242,102},{91,313,62,64},{31,606,180,91}};
    unsigned group=0;
    if(category.find("Shotgun")!=category.npos) group=1;
    if(category.find("Sniper")!=category.npos) group=2;
    if(category.find("Rocket")!=category.npos) group=3;
    if(category.find("Missile")!=category.npos) group=4;
    if(category.find("Grenade")!=category.npos) group=5;
    if(category.find("Special")!=category.npos) group=6;
    const auto& r=regions[group];
    const float scale=std::min(width/r.w,height/r.h);
    Sprite(c,kWeapons,x+(width-r.w*scale)*.5f,y+(height-r.h*scale)*.5f,r.w*scale,r.h*scale,r.u,r.v,r.w,r.h);
  }
  void Tag(const Canvas& c,float x,float y,std::string_view text) const {
    c.Text(text,x,y,16,kLight,470,true,1.6f);
  }
  void Details(const Canvas& c,const Screen& s) {
    const auto& row=s.choices[s.selected];
    if(s.page==Page::kHeadquarters || s.page==Page::kStorage) {
      if(s.stats[0].empty()) return;
      const bool hq=s.page==Page::kHeadquarters;
      Panel(c,764,hq?336:378,426,hq?244:202,true);
      if(hq) {
        c.Text("Class",789,355,22,kLight,228,false);
        c.Text(s.wing?"Wing Diver":"Ranger",1026,355,23,kAmber,144);
        c.Rect(789,389,374,1,kLine);
      }
      for(unsigned i=0;i<4;++i) {
        const float y=397+42.f*i;
        c.Text(s.stats[i*2],789,y,22,kLight,228,false);
        c.Text(s.stats[i*2+1],1026,y,23,kWhite,144);
        if(i<3) c.Rect(789,y+34,374,1,kLine);
      }
    } else if(s.page==Page::kLobby) {
      Panel(c,673,175,520,369,true);
      Tag(c,704,202,"ONLINE CO-OP");
      c.Symbol(Icon::kSquad,1140,212,kGreen);
      for(unsigned i=0;i<2;++i) {
        const float y=259+i*137;
        const auto* seat=s.stats.data()+i*4;
        const bool here=!seat[0].empty();
        c.Rect(704,y-18,457,1,kLine);
        c.draw->AddCircleFilled(c.Point(712,y+10),5*c.unit,here?kGreen:kLight);
        c.Text(i?"GUEST":"HOST",731,y,16,kLight,120,true,1.3f);
        c.Text(seat[3],1110,y,16,kAmber,55,true,1);
        c.Text(here?seat[0]:"Waiting for player",704,y+23,29,here?kWhite:kLight,447);
        c.Text(seat[1],704,y+69,21,kLight,226,false);
        c.Text(seat[2],1028,y+69,20,kGreen,134);
      }
    } else if(s.page==Page::kHost || s.page==Page::kJoin) {
      const bool host=s.page==Page::kHost;
      Panel(c,673,174,520,370,true);
      Tag(c,704,203,host?"CREATE A ROOM":"ACCEPT AN INVITE");
      c.Rect(704,240,457,1,kLine);
      c.Text(host?"Direct connection":"Invite link",704,263,26,kWhite,442);
      c.Paragraph(host?s.info:"Paste the full edf:// or edf+relay:// link from your host. Choose Connect to join.",
                  704,304,21,kLight,451,3);
      c.Text(host?"Private relay":"Deploy together",704,389,26,kWhite,442);
      c.Paragraph(host?"Paste an edf-relay:// ticket, create a room and copy the invite for your teammate.":
                       "Choose the host's mission and difficulty. Both PCs need the same mods.",
                  704,430,21,kLight,451,3);
    } else if(s.page==Page::kOnline && s.wing) {
      Panel(c,673,181,520,362,true);
      Tag(c,704,208,"CURRENT CLASS");
      c.Symbol(Icon::kWings,1140,252,kGreen);
      c.Text("Wing Diver",703,235,35,kWhite,405);
      c.Rect(704,295,457,1,kLine);
      for(unsigned i=0;i<2;++i) {
        c.Text(i?"02":"01",704,322+i*45,19,kAmber,46);
        c.Text(s.stats[i],753,319+i*45,23,kWhite,399);
      }
      c.Paragraph(s.info,704,428,21,kLight,450,3);
    } else if(s.page==Page::kMap && s.selected>0) {
      MissionArt(0);
      Panel(c,657,170,536,379,true);
      c.Shade(672,185,506,158,IM_COL32(44,84,117,255),IM_COL32(7,19,33,255));
      Sprite(c,kPreview,672,185,506,158,1,29,478,149);
      c.Shade(672,219,506,124,IM_COL32(1,6,12,0),IM_COL32(1,6,12,236));
      c.Text(row.label,696,284,35,kWhite,441);
      Tag(c,688,372,"MAP 01    /    ARRIVAL");
      c.Paragraph(s.info,688,417,22,kWhite,476,4);
    } else if(s.page==Page::kResults) {
      Panel(c,623,102,572,486,true);
      Tag(c,654,129,"EQUIPMENT ACQUIRED");
      c.Text(std::format("{:02}",s.total),1097,123,24,kAmber,65);
      c.Rect(654,166,509,1,kLine);
      if(s.rewards.empty()) c.Text("No equipment acquired.",654,200,24,kLight,478,false);
      for(unsigned i=0;i<s.rewards.size();++i) {
        c.Text(std::format("{:02}",s.first+i+1),654,184+i*25,17,kAmber,45);
        c.Text(s.rewards[i],706,181+i*25,20,kWhite,456);
      }
      if(s.total>15) {
        c.Rect(1177,184,3,375,kLine);
        c.Rect(1177,184+375.f*s.first/s.total,3,375.f*15/s.total,kAmber);
      }
    } else if(s.page==Page::kMission || s.page==Page::kDifficulty) {
      MissionArt(s.mission_index);
      Panel(c,642,139,552,449,true);
      c.Shade(659,154,518,175,IM_COL32(45,88,114,238),IM_COL32(4,16,29,255));
      Sprite(c,kPreview,659,154,518,175,1,25,478,161);
      c.Shade(659,213,518,116,IM_COL32(1,5,12,0),IM_COL32(1,5,12,249));
      c.Text(s.mission,677,276,34,kWhite,485);
      c.Paragraph(s.info,671,344,19.5f,kWhite,497,8,22);
      c.Rect(671,533,491,1,kLine);
      const bool difficulty=s.page==Page::kDifficulty;
      Tag(c,671,551,difficulty?"DIFFICULTY":"CLASS");
      c.Text(difficulty?row.label:s.wing?"Wing Diver":"Ranger",1007,545,24,kAmber,158);
    } else if(s.page==Page::kEquipment) {
      Panel(c,673,201,520,329,true);
      if(!row.value.empty()) {
        const auto at=row.value.find('(');
        const auto name=row.value.substr(0,at);
        auto type=at==row.value.npos?std::string{}:row.value.substr(at+1);
        if(!type.empty() && type.back()==')') type.pop_back();
        Weapon(c,type,709,236,444,123);
        c.Text(name,705,384,34,kWhite,460);
        c.Rect(706,438,451,1,kLine);
        c.Text(type,706,465,23,kLight,335,false);
        c.Text(s.category,1061,464,22,kAmber,106);
      } else {
        Tag(c,705,232,"EQUIPPED");
        for(unsigned i=0;i+1<s.count && i<3;++i) {
          c.Text(s.choices[i].label,705,271+78.f*i,19,kLight,452,false);
          c.Text(s.choices[i].value,705,294+78.f*i,24,kWhite,452);
        }
      }
    } else if(s.page==Page::kWeapons) {
      Panel(c,642,139,552,449,true);
      Tag(c,672,163,"CATEGORY");
      c.Text(std::format("{:02} / 07",s.group+1),1073,160,20,kAmber,100);
      c.Text(s.title,670,187,31,kWhite,495);
      for(unsigned i=0;i<7;++i) c.Rect(672+70.f*i,233,64,4,i==s.group?kAmber:kLine);
      if(!s.disabled[s.selected]) {
        Weapon(c,s.title,669,260,221,91);
        c.Text(row.label,670,370,26,kWhite,229);
        unsigned n=0;
        for(const auto& a:s.stats) if(!a.empty() && n<7) {
          const auto split=a.find(':');
          const float y=251+n++*25.f;
          if(split!=a.npos) {
            c.Text(a.substr(0,split),913,y,18,kLight,140,false);
            c.Text(a.substr(split+1),1051,y,18,kWhite,125);
          } else c.Text(a,913,y,18,kWhite,264,false);
        }
        c.Rect(671,433,493,1,kLine);
        c.Paragraph(s.info,671,451,18.5f,kLight,500,5,22);
      } else {
        c.Symbol(Icon::kWeapon,680,284,kLight);
        c.Text("No weapons found",713,268,25,kWhite,435);
        c.Paragraph("Collect weapon boxes in missions to expand your arsenal.",672,323,22,kLight,480,3);
      }
    } else if(s.page==Page::kPlayerSettings) {
      const float offset=s.group?62.f:0.f;
      Panel(c,648,146+offset,546,437-offset*2,true);
      Tag(c,677,173+offset,"CONTROLLER");
      c.Text(s.category,1090,169+offset,22,kAmber,72);
      c.Text(s.info,676,196+offset,30,kWhite,446);
      c.Rect(677,242+offset,488,1,kLine);
      for(unsigned i=0;i<7 && !s.stats[i].empty();++i) {
        const float y=257+offset+44*i;
        const bool lit=i+6==s.selected+s.first;
        if(lit) c.Rect(674,y-4,493,36,IM_COL32(255,195,68,32));
        c.Text(s.stats[i],684,y,22,lit?kAmber:kLight,304);
        c.Text(s.categories[i],1010,y,22,lit?kAmber:kWhite,151);
        if(i<6 && !s.stats[i+1].empty()) c.Rect(677,y+34,488,1,kLine);
      }
    } else if(s.page==Page::kWingSlots || s.page==Page::kWingWeapons || s.page==Page::kWingEquip) {
      Panel(c,642,139,552,449,true);
      Tag(c,671,163,std::format("WING DIVER    /    WEAPON {}",s.slot+1));
      c.Text(s.stats[0],1080,160,21,kAmber,96);
      c.Text(s.info,670,194,s.info.size()>27?25.f:32.f,kWhite,496);
      c.Text(s.category,673,244,21,kLight,400,false);
      c.Text(std::format("{:02} / 08",s.group+1),1080,243,18,kAmber,90);
      for(unsigned i=0;i<8;++i) c.Rect(672+62.f*i,279,56,4,i==s.group?kAmber:kLine);
      if(!s.info.empty()) {
        static constexpr std::string_view fields[]={"Capacity","Damage","Reload","Shots","Rate of Fire","Range"};
        for(unsigned i=0;i<6;++i) {
          float bx=672+253.f*(i%2),by=305+57.f*(i/2);
          c.Text(fields[i],bx,by,18,kLight,108,false);
          c.Text(s.stats[i+1],bx+111,by-2,21,kWhite,123);
          c.Rect(bx,by+35,233,1,kLine);
        }
        c.Symbol(Icon::kWings,690,519,kGreen);
        c.Text("Energy Cost",724,493,18,kLight,225,false);
        c.Text(s.stats[7],724,518,25,kGreen,161);
        if(s.energy_cost>=0) {
          c.Rect(893,514,263,12,kLine);
          c.Rect(893,514,263*s.energy_cost,12,s.energy_cost>.7f?kAmber:kGreen);
          for(unsigned i=1;i<10;++i) c.Rect(893+i*26.3f,514,2,12,kInk);
        }
      }
    } else if(s.page==Page::kClass) {
      const bool wing=s.selected!=0;
      Panel(c,663,191,527,362,true);
      Tag(c,694,219,s.selected==2?"EQUIPPED WEAPONS":wing?"AIRBORNE INFANTRY":"GROUND INFANTRY");
      c.Text(s.selected==2?s.choices[1].label:row.label,692,247,44,kWhite,430);
      c.Symbol(row.icon,1142,269,kAmber);
      c.Rect(694,315,465,1,kLine);
      if(wing) {
        for(unsigned i=0;i<2;++i) {
          c.Text(s.stats[i],695,336+48.f*i,25,kWhite,344);
          c.Text(std::format("{:02}",i+1),1123,338+48.f*i,19,kAmber,42);
        }
        c.Paragraph(s.selected==2?"Choose a slot to browse weapons. Use Left and Right to switch categories.":
                    "Your jetpack and both weapons share a plasma generator. Touch down before it runs dry.",
                    694,452,20,kLight,464,3);
      } else {
        c.Paragraph("Take two weapons into battle. Roll to evade attacks, commandeer vehicles and trade gear at headquarters.",
                    694,345,23,kLight,460,5);
      }
    } else if(s.page==Page::kGraphics) {
      Panel(c,674,251,516,273,true);
      Tag(c,706,277,"LIGHTING");
      c.Text(s.status,704,301,30,kWhite,445);
      c.Rect(706,354,447,1,kLine);
      Tag(c,706,379,"RENDERING");
      c.Text(s.detail,704,403,30,kWhite,448);
      if(!s.stats[0].empty()) c.Text(s.stats[0],706,461,20,kGreen,450,false);
    } else if(s.page==Page::kConfirm) {
      Panel(c,626,211,565,281,true);
      Tag(c,656,238,"EARTH DEFENSE FORCE");
      c.Rect(656,273,506,1,kLine);
      c.Paragraph(s.info,656,298,24,kWhite,502,6);
    }
  }
  void Connection(const Canvas& c,const Screen& s) const {
    if(!s.connected) return;
    auto number=campaign_?campaign_->Number(s.host_mission):0;
    bool target=s.host_mission!=0;
    std::string label=target?(number?std::format("HOST   MISSION {:02}",number):
                                     std::format("HOST   M{:03}",s.host_mission)):"CONNECTED";
    const float x=target?956.f:1032.f;
    c.Rect(x,47,1200-x,39,IM_COL32(7,20,29,215));
    c.draw->AddCircleFilled(c.Point(x+21,66),5*c.unit,kGreen);
    c.Text(label,x+38,56,17,kGreen,1161-x,true,.9f);
  }
  void Loading(const Canvas& c,const Screen& screen,int64_t now) const {
    // Keep EDF's rotating equipment art and controller instructions intact.
    // The stock spinning caption lives exclusively in the bottom strip.
    const auto clear=IM_COL32(5,14,22,0),solid=IM_COL32(5,14,22,255);
    const float start=c.Point(0,550).y,end=c.Point(0,568).y;
    c.draw->AddRectFilledMultiColor({0,start},{c.size.x,end},clear,clear,solid,solid);
    c.draw->AddRectFilled({0,end},c.size,solid);
    c.Rect(78,596,1124,1,kLine);
    const float progress=float(now%1850)/1850.f;
    const float t=.5f-.5f*std::cos(progress*6.2831853f);
    c.Rect(78+t*983,595,141,3,kAmber);
    if(!screen.mission.empty()) {
      Tag(c,79,619,"DEPLOYING");
      c.Text(screen.mission,77,643,31,kWhite,603);
      if(!screen.detail.empty()) c.Text(screen.detail,711,647,23,kLight,190,false);
    } else {
      if(textures_[kLogo]) Sprite(c,kLogo,72,611,306,76,0,0,1024,256);
      else c.Text("EARTH DEFENSE FORCE",77,642,26,kWhite,502,true,1.3f);
    }
    c.Text("Now Loading",963,637,26,kWhite,182);
    for(int i=0;i<4;++i) {
      float x=1153+i*13.f;
      auto color=i==int(now/176)%4?kWhite:kAmber;
      c.Line(x,644,x-9,663,color,6);
    }
  }
  void Start(const Canvas& c,const Screen& s,int64_t now) const {
    if(textures_[kLogo]) Sprite(c,kLogo,196,141,888,222,0,0,1024,256);
    else c.Text("EARTH DEFENSE FORCE",251,218,64,kWhite,839,true,2);
    const auto pulse=.5f+.5f*std::sin(float(now%2200)*.002856f);
    c.Shade(365,479,551,83,IM_COL32(10,19,28,122),IM_COL32(0,5,10,217));
    c.Rect(365,479,551,2,IM_COL32(255,198,67,128+int(pulse*127)));
    c.Rect(365,561,551,1,kLine);
    c.Symbol(Icon::kArrow,419,520,kAmber);
    c.Text(s.title,461,501,30,kWhite,433);
    c.Text(keys_[4].empty()?"ENTER    /    START":keys_[4]+"    /    START",556,601,16,kLight,220,true,1.8f);
#if defined(EDF2027_BUILD_MULTIPLAYER)
    const auto& io=ImGui::GetIO();
    const auto a=c.Point(365,479),b=c.Point(916,562);
    if(!scripted && !io.WantCaptureMouse && io.MousePos.x>=a.x && io.MousePos.x<b.x &&
       io.MousePos.y>=a.y && io.MousePos.y<b.y) {
      c.Stroke(365,479,551,83,kAmber);
      if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) RetailPointer(s,0,Action::Accept);
    }
#endif
  }
  void Hud(const Canvas& c,const CombatHud& h,float dt,bool enter) {
    // Align with EDF's safe-area canvas. The live radar, contact markers,
    // reticle, and Ranger weapon silhouette continue to be drawn by EDF.
    const auto inset=IM_COL32(5,14,22,255),steel=IM_COL32(138,168,184,255);
    const float value=std::clamp(float(h.hp)/std::max(h.max_hp,1),0.f,1.f);
    const auto health=value<.25f?IM_COL32(255,96,72,255):value<.5f?kAmber:IM_COL32(91,231,182,255);
    if(enter || value>=vitality_) vitality_=value;
    else vitality_+=(value-vitality_)*(1.f-std::exp(-dt*4));
    // Steel-cased vertical armor meter. Keep the silhouette and inset of
    // the 360 HUD, including the second line for maximum armor.
    c.Rect(94,331,54,271,inset);
    c.Shade(96,333,50,266,IM_COL32(100,131,153,255),IM_COL32(24,44,63,255),true);
    c.Rect(103,342,37,244,inset);
    c.Rect(108,347,27,234,IM_COL32(23,52,65,255));
    c.Rect(108,581-234*vitality_,27,234*vitality_,IM_COL32(236,97,80,255));
    if(value>0) {
      c.Shade(108,581-234*value,27,234*value,health,IM_COL32(23,104,99,255));
      c.Rect(108,581-234*value,27,2,kWhite);
      c.Rect(108,581-234*value,3,234*value,health);
    }
    for(int i=1;i<8;++i) {
      const float y=581-(234.f/8.f)*i;
      c.Rect(103,y,i%2?9:34,i%2?1:2,i%2?steel:inset);
    }
    c.Rect(94,590,112,49,inset);
    c.Rect(94,630,146,54,inset);
    c.Rect(95,333,2,349,steel);
    c.Rect(97,590,108,2,health);
    c.Rect(205,590,2,40,steel);
    c.Rect(205,630,35,2,steel);
    c.Rect(238,630,2,54,steel);
    c.Rect(96,682,142,2,steel);
    auto digits=[](int n) { return n<1000?28.f:n<10000?24.f:n<100000?19.f:n<1000000?17.f:13.f; };
    const auto hpSize=digits(h.hp),maxSize=std::min(22.f,digits(h.max_hp));
    c.Text("HP",104,603,16,kLight,26,true,1);
    c.Text(std::to_string(h.hp),133,611-hpSize*.5f,hpSize,health,67);
    c.Text("MAX",104,646,16,kLight,43,true,1);
    c.Text(std::to_string(h.max_hp),153,654-maxSize*.5f,maxSize,kWhite,79);
    // Align the outer ticks with the native scanner. Its live blips and the
    // moving bearing wedge are never covered by a duplicate or a screenshot.
    c.Ring(1061,149,94,IM_COL32(4,16,18,183),4);
    for(unsigned i=0;i<24;++i) {
      const float arc=i*3.14159265f/12;
      float x=std::cos(arc),y=std::sin(arc),r=i%6?97.f:101.f;
      c.Line(1061+93*x,149+93*y,1061+r*x,149+r*y,i%6?IM_COL32(157,244,204,175):kWhite,i%6?1:2);
    }
    // Keep the reticle and center of the playfield free of decoration.
    if(h.wing) {
      c.Rect(911,532,273,70,inset);
      c.Shade(913,534,269,65,IM_COL32(13,37,49,255),IM_COL32(6,23,31,255));
      c.Symbol(Icon::kWings,947,566,kGreen);
      c.Text(h.emergency?"Emergency charge":h.flying?"Flight":"Plasma",975,543,17,
             h.emergency?kAmber:kLight,152);
      c.Text(std::to_string(int(h.energy*100))+"%",1121,543,17,kWhite,58);
      c.Rect(976,575,189,8,IM_COL32(33,64,78,255));
      c.Rect(976,575,189*h.energy,8,h.emergency?kAmber:kGreen);
      for(unsigned i=1;i<10;++i) c.Rect(976+18.9f*i,575,2,8,inset);
    }
    c.Rect(911,602,273,76,inset);
    c.Shade(912,605,271,71,IM_COL32(22,45,61,255),IM_COL32(4,17,27,255),true);
    c.Rect(911,602,273,2,kGreen);
    c.Text(h.weapon,927,610,22,kWhite,242);
    auto ammo=h.capacity>0?std::clamp(float(h.ammo)/h.capacity,0.f,1.f):0.f;
    c.Rect(927,650,101,7,IM_COL32(39,64,78,255));
    c.Rect(927,650,101*ammo,7,ammo>.2f?kGreen:kAmber);
    c.Text(h.rounds,1045,636,24,h.capacity && !h.ammo?kAmber:kWhite,131);
    if(!h.ally.empty()) {
      c.Rect(92,81,289,80,IM_COL32(3,14,22,233));
      c.Rect(92,81,3,80,kGreen);
      c.Symbol(Icon::kSquad,118,107,kGreen);
      c.Text(h.ally,142,92,22,kWhite,229);
      c.Text(h.ally_class,110,122,17,kLight,123,false);
      if(h.ally_hp>=0 && h.ally_max>0) {
        c.Text(std::format("{} / {}",h.ally_hp,h.ally_max),251,122,17,kWhite,124);
        c.Rect(110,148,249,4,kLine);
        c.Rect(110,148,249*std::min(1.f,float(h.ally_hp)/h.ally_max),4,h.ally_hp?kGreen:kAmber);
      }
    }
  }
  void OnDraw(ImGuiIO& io) override {
    auto& frames=State();
    Upload();
    const auto now=Now(), stamp=frames.drawn.load(std::memory_order_acquire);
    if(!stamp || io.DisplaySize.x<128 || io.DisplaySize.y<128) {
      last_=0;
      return;
    }
    Screen screen;
    {
      std::lock_guard lock(frames.mutex);
      const auto page=frames.view.page;
      // HUD and loading are retired by the guest presentation hook. Others
      // have a short hold for retail close/open animations between windows.
      if(page!=Page::kHud && page!=Page::kLoading && now-stamp>(page==Page::kStart?1900:260)) {
        last_=0;
        return;
      }
      screen=frames.view;
    }
    if(!screen.count || screen.selected>=screen.count || screen.count>screen.choices.size()) return;
    const bool entering=!last_ || screen.page!=page_;
    const auto dt=std::clamp(float(now-last_)/1000.f,0.f,.05f);
    if(!last_) {
      art_=old_=screen.art;
      fade_=1;pan_=0;
    } else if(screen.art!=art_) {
      old_=art_; art_=screen.art;
      fade_=0; pan_=0;
    }
    if(entering) {
      page_=screen.page;
      selection_=float(screen.selected);
      slide_=18;
    }
    pan_+=dt;
    fade_=std::min(1.f,fade_+dt*5);
    selection_+=(screen.selected-selection_)*(1-std::exp(-30*dt));
    selection_=std::clamp(selection_,0.f,float(screen.count-1));
    slide_*=std::exp(-18*dt);
    last_=now;
    Canvas c;
    if(page_==Page::kHud || page_==Page::kLoading || page_==Page::kPause) c.MatchGameHud();
    if(page_==Page::kHud) {Hud(c,screen.hud,dt,entering);return;}
    if(page_==Page::kLoading) {Loading(c,screen,now);return;}
    const bool paused=page_==Page::kPause;
    if(paused) {
      if(screen.hud.max_hp>0) Hud(c,screen.hud,dt,entering);
      c.draw->AddRectFilled({0,0},c.size,IM_COL32(1,7,13,151));
      // Keep the live field behind the centered command window, including
      // the native minimap. A solid backing covers the stock prompt.
      c.Rect(381,99,518,522,IM_COL32(3,12,20,255));
      Panel(c,381,99,518,522,true);
      c.Text(screen.mission,420,499,24,kWhite,301);
      c.Text(screen.detail,742,501,20,kAmber,118);
      c.Rect(416,547,448,1,kLine);
    } else BackdropImage(c);
    Hints(entering);
    if(page_==Page::kStart) {Start(c,screen,now);Cursor(c,io,now);return;}
    if(page_==Page::kDeploying) {
      MissionArt(screen.mission_index);
      Sprite(c,kLogo,72,49,446,112,0,0,1024,256);
      Panel(c,577,160,614,345,true);
      Sprite(c,kPreview,591,174,586,317,40,1,400,216);
      Tag(c,80,253,screen.wing?"AIRBORNE INFANTRY":"GROUND INFANTRY");
      c.Text(screen.wing?"Wing Diver":"Ranger",76,290,56,kWhite,461);
      c.Rect(79,386,387,2,kAmber);
      if(screen.wing) for(unsigned i=0;i<2;++i) {
        c.Text(i?"02":"01",80,412+39*i,19,kAmber,34);
        c.Text(screen.stats[i],126,409+39*i,23,kWhite,412);
      }
      Loading(c,screen,now);
      return;
    }
    if(page_==Page::kNotice) {
      Panel(c,307,246,666,223,true);
      Tag(c,340,278,"EARTH DEFENSE FORCE");
      c.Rect(340,314,596,1,kLine);
      c.Paragraph(screen.info,340,344,25,kWhite,599,4);
      return;
    }
    const float x=(paused?421.f:78.f)-slide_;
    const float row=screen.count>=7?45.f:screen.count==6?52.f:screen.count>4?57.f:66.f;
    const float top=screen.count>2?216.f:257.f;
    const bool home=page_==Page::kPlay;
    const bool player=page_==Page::kPlayerSettings;
    const bool assigning=player && screen.first+screen.selected>=6 && screen.first+screen.selected+2<screen.total;
    const bool categories=page_==Page::kWeapons || page_==Page::kWingWeapons;
    const bool no_back=page_==Page::kDefeat || page_==Page::kResults;
    const auto command=[&](unsigned i,Action action) {
      return Pointer(page_,screen.first+i,action,screen.group);
    };
    if(!paused) {
      if(textures_[kLogo]) Sprite(c,kLogo,72,37,400,100,0,0,1024,256);
      else c.Text("EARTH DEFENSE FORCE",77,63,26,kWhite,456,true,1.4f);
      Connection(c,screen);
    }
    Plate(c,x,137,screen.title);
    Details(c,screen);
    const float hi=top+selection_*row,cell=row-7;
    Panel(c,x-6,top-5,450,screen.count*row+3,false);
    for(unsigned i=0;i<screen.count;++i) {
      const float y=top+i*row;
      c.Shade(x,y,438,cell,IM_COL32(125,61,61,52),IM_COL32(44,9,12,35),true);
      if(i+1<screen.count) c.Rect(x,y+cell+3,438,1,IM_COL32(196,142,126,66));
    }
    Selection(c,x,hi,cell);
    const auto hit=[&](float x,float y,float w,float h) {
      auto a=c.Point(x,y),b=c.Point(x+w,y+h);
      return !scripted && !io.WantCaptureMouse && io.MousePos.x>=a.x && io.MousePos.x<b.x &&
             io.MousePos.y>=a.y && io.MousePos.y<b.y;
    };
    const bool pressed=ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    c.draw->PushClipRectFullScreen();
    for(unsigned i=0;i<screen.count;++i) {
      const auto& choice=screen.choices[i];
      const float y=top+row*i,center=y+cell*.5f;
      const bool lit=std::abs(selection_-float(i))<.5f;
      const auto fg=lit?kInk:screen.disabled[i]?IM_COL32(153,140,146,254):kWhite;
      const float height=screen.count>=6?24:screen.count>=5?27:29;
      const bool show_value=!choice.value.empty() && page_!=Page::kEquipment;
      c.Symbol(choice.icon,x+37,center,lit?kInk:screen.disabled[i]?fg:kLight);
      c.Text(choice.label,x+71,center-height*.6f,height,fg,show_value?208:322);
      if(show_value) {
        if(home || (player && screen.first+i>=6)) c.Text(choice.value,x+288,center-12,20,lit?kInk:kGreen,130);
        else {
          c.Text(choice.value,x+298,center-12,player?19:22,lit?kInk:kGreen,96);
          c.Line(x+291,center-5,x+285,center,fg,2);
          c.Line(x+291,center+5,x+285,center,fg,2);
          c.Line(x+394,center-5,x+400,center,fg,2);
          c.Line(x+394,center+5,x+400,center,fg,2);
        }
      } else if(screen.checked==int(i) || screen.checked_alt==int(i))
        c.Symbol(Icon::kCheck,x+406,center,lit?kInk:kGreen);
      else if(screen.checked<0 && lit && !screen.disabled[i]) {
        c.Line(x+410,center-7,x+417,center,kInk,3);
        c.Line(x+417,center,x+410,center+7,kInk,3);
      }
      if(hit(x,y,442,row)) {
        if(screen.window) {
#if defined(EDF2027_BUILD_MULTIPLAYER)
          if(pressed) {
            auto action=Action::Accept;
            if(show_value && (!player || screen.first+i<6) && hit(x+255,y,189,row)) action=hit(x+255,y,84,row)?Action::Left:Action::Right;
            RetailPointer(screen,i,action);
          } else if(io.MouseDelta.x || io.MouseDelta.y) RetailPointer(screen,i,Action::Focus);
#endif
        } else if(pressed) menu_pointer=command(i,Action::Accept);
        else if(io.MouseDelta.x || io.MouseDelta.y) {
          int expected=-1;
          menu_pointer.compare_exchange_strong(expected,command(i,Action::Focus));
        }
      }
    }
    c.draw->PopClipRect();
    if(page_==Page::kResults) {
#if defined(EDF2027_BUILD_MULTIPLAYER)
      if(hit(623,102,572,486) && io.MouseWheel && screen.total>15)
        RetailPointer(screen,0,io.MouseWheel>0?Action::Up:Action::Down);
#endif
    } else if(screen.total>screen.count) {
      float length=screen.count*row;
      if(hit(x-12,top,501,length) && io.MouseWheel) {
        auto action=io.MouseWheel>0?Action::Up:Action::Down;
#if defined(EDF2027_BUILD_MULTIPLAYER)
        if(screen.window) RetailPointer(screen,screen.selected,action);
        else
#endif
        menu_pointer=command(screen.selected,action);
      }
      c.Rect(x+465,top,4,length,kLine);
      c.Rect(x+465,top+length*screen.first/screen.total,4,length*screen.count/screen.total,kAmber);
    }
    float line=top+row*screen.count+23.f;
    if(page_!=Page::kGraphics && !paused) {
      if(!screen.status.empty()) {
        if((page_==Page::kHost || page_==Page::kJoin || page_==Page::kLobby) && screen.status.size()>25) {
          c.Paragraph(screen.status,x,line,22,kWhite,554,2);
          line+=59;
        } else {
          c.Text(screen.status,x,line,24,kWhite,562);
          line+=36;
        }
      }
      if(!screen.detail.empty()) {
        if(page_==Page::kLobby && screen.detail.size()>25) {
          c.Paragraph(screen.detail,x,line,21,kLight,553,2);
          line+=54;
        } else {
          c.Text(screen.detail,x,line,21,kLight,553,false);
          line+=33;
        }
      }
    }
    const auto& hint=screen.choices[screen.selected].hint;
    if(!screen.message.empty()) c.Paragraph(screen.message,x,line,21,kAmber,537,2);
    else c.Paragraph(hint,x,line,21,kLight,530,2);
    if(!paused) c.Rect(77,622,1125,1,IM_COL32(214,225,241,85));
    const auto acceptX=paused?435.f:92.f,cancelX=acceptX+(keyboard_?157.f:139.f),hintY=paused?582.f:667.f;
    const auto extraX=keyboard_?435.f:365.f;
    const auto selectW=keyboard_?147.f:121.f,backW=keyboard_?175.f:113.f;
    if(assigning) {
      c.Text("Select Return to finish",88,653,21,kWhite,382);
    } else {
      Prompt(c,acceptX,"A","Select",kGreen,hintY);
      if(!no_back) Prompt(c,cancelX,"B",page_==Page::kLobby?"Leave room":"Back",IM_COL32(255,119,105,255),hintY);
    }
    if(home) Prompt(c,extraX,"Y","Operations",kAmber);
    if(page_==Page::kHost || page_==Page::kJoin) Prompt(c,extraX,"X","Paste",IM_COL32(112,187,255,255));
    const bool arrows=categories || page_==Page::kSettings || page_==Page::kVersus ||
                      (player && screen.first+screen.selected<6);
    if(arrows) {
      c.Text("<   >",extraX+3,653,22,kAmber,70);
      c.Text(categories?"Category":"Adjust",extraX+64,655,21,kWhite,180);
    }
#if defined(EDF2027_BUILD_MULTIPLAYER)
    if(screen.window) {
      if(!no_back && ((pressed && !assigning && hit(cancelX-24,hintY-27,backW,51)) ||
          (!scripted && !io.WantCaptureMouse && ImGui::IsMouseClicked(ImGuiMouseButton_Right))))
        RetailPointer(screen,screen.selected,Action::Cancel);
      else if(pressed && !assigning && hit(acceptX-24,hintY-27,selectW,51)) RetailPointer(screen,screen.selected,Action::Accept);
      else if(arrows && pressed && hit(extraX-10,640,72,51))
        RetailPointer(screen,screen.selected,hit(extraX-10,640,36,51)?Action::Left:Action::Right);
    }
#endif
    if(!screen.window) {
      if((pressed && hit(cancelX-24,640,page_==Page::kLobby?245.f:backW,51)) ||
         (!scripted && !io.WantCaptureMouse && ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
        menu_pointer=command(screen.selected,Action::Cancel);
      else if(pressed && hit(acceptX-24,640,selectW,51))
        menu_pointer=command(screen.selected,Action::Accept);
      else if(categories && pressed && hit(extraX-10,640,72,51))
        menu_pointer=command(screen.selected,hit(extraX-10,640,36,51)?Action::Left:Action::Right);
      else if(pressed && hit(extraX-20,640,180,51) && (home || page_==Page::kHost || page_==Page::kJoin))
        menu_pointer=command(screen.selected,Action::Extra);
    }
    const float brand=paused?757.f:1099.f;
    c.Text("EDF",brand,hintY-12,18,kLight,48,true,2);
    c.Text("2027",brand+50,hintY-12,18,kWhite,64,true,2);
    for(int i=0;i<3;++i) c.Line(brand-23-i*8,hintY-8,brand-29-i*8,hintY+6,kAmber,4);
    Cursor(c,io,now);
  }
  void Cursor(const Canvas& c,const ImGuiIO& io,int64_t now) {
    if(io.MouseDelta.x || io.MouseDelta.y) mouse_=now;
    if(!scripted && now-mouse_<2200 && !io.WantCaptureMouse && io.MousePos.x>=0 && io.MousePos.y>=0) {
      const auto m=io.MousePos;
      c.draw->AddTriangleFilled(m,{m.x+5,m.y+19},{m.x+16,m.y+12},kWhite);
      c.draw->AddTriangle(m,{m.x+5,m.y+19},{m.x+16,m.y+12},kInk,1.4f);
    }
  }
  int64_t mouse_=0;
};
}  // namespace

void InstallScreen(rex::ui::ImGuiDrawer* drawer, rex::ui::ImmediateDrawer* backend) {
  if(drawer && backend) new OperationsScreen(drawer,*backend);
}
void ReadArt(const std::filesystem::path& root) {
  auto& frames=State();
  std::lock_guard lock(frames.mutex);
  frames.art=std::async(std::launch::async,[root] {
    XuiArt archive(root/"XUI"/"XuiRes.xzp");
    Gallery gallery{};
    auto& photos=gallery.images;
    const char* files[]={"Loading_Skin_01\\loading_bg_06_01.dds","staff\\staff_24_01.dds",
                         "Loading_Skin_02\\loading_bg_11_01.dds","staff\\staff_25_01.dds",
                         "title_01\\title_01_19.dds"};
    static_assert(std::size(files)==kCount+1);
    for(size_t i=0;i<std::size(files);++i) {
      try { photos[i]=archive.Get(files[i]); }
      catch(const std::exception& e) { REXLOG_WARN("EDF operations: {}: {}",files[i],e.what()); }
    }
    try {
      SystemArt system(root/"System"/"Resource.Dxb");
      photos[kWindow]=system.Get(u"window_03.dds");
      photos[kPlate]=system.Get(u"titlebar.dds");
      photos[kEnergy]=system.Get(u"\u4f53\u529b\u30b2\u30fc\u30b8_03.dds");
      photos[kScanner]=system.Get(u"\u30ec\u30fc\u30c0\u30fc_03.dds");
      photos[kWeapons]=system.Get(u"weapon_02.dds");
      photos[kSpecial]=system.Get(u"weapon_03.dds");
    } catch(const std::exception& e) { REXLOG_WARN("EDF menu atlases: {}",e.what()); }
    try { gallery.campaign=std::make_unique<CampaignArt>(root); }
    catch(const std::exception& e) { REXLOG_WARN("EDF campaign artwork: {}",e.what()); }
    return gallery;
  });
}
void PublishScreen(Screen frame) {
  auto& frames=State();
  std::lock_guard lock(frames.mutex);
  frames.view=std::move(frame);
}
void MarkVisible(bool shown) {
  State().drawn.store(shown?Now():0,std::memory_order_release);
  if(!shown) menu_pointer.store(-1);
}
}  // namespace edf::front
