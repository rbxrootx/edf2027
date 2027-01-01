#pragma once
// Translate one frame of the retail UI into an owned presentation snapshot.
// EDF still runs its window graph, controller repeats, localization, audio,
// transitions, mission unlocks and save handling. Never mutate a selection
// field, and leave the original draw visible if a window isn't understood.
#include "operations_screen.h"
#include "console/console_guest.h"
#include "wing_diver.h"
#include "multiplayer/client_session.h"
#include <rex/logging.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace edf::front::retail {
using console::GuestMemory;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

enum Window : uint32_t {
  Save=0x820116e8, Load=0x8201173c, Start=0x82011d3c, Confirm=0x82012b5c,
  Defeat=0x82012c28, PlayerSettings=0x8201388c, Results=0x82013c7c,
  Title=0x82013954, TitleBar=0x8201399c,
  Hq=0x8201478c, Versus=0x82014a74, Pause=0x82014b80, Equipment=0x82014cdc,
  SaveInfo=0x82015384, HqInfo=0x8201566c,
  Status=0x820157f8, Mission=0x820158b4, Settings=0x820159f8, Weapons=0x82015b98,
  Briefing=0x82015c78, Difficulty=0x82015d6c, WeaponInfo=0x82015dac
};
struct Binding {
  uint32_t address=0, type=0, index=0, group=0;
  float scroll=0;
  bool active=false;
};
struct Line {
  std::string text;
  int x=0,y=0;
  bool disabled=false;
};
struct Pane {
  Binding window;
  std::vector<Line> lines;
};
struct Capture {
  std::vector<Pane> panes;
  std::string weapon,rounds;
  bool hide=false,loading=false,frontend=false;
};
struct Request {
  uint32_t window=0;
  Page page{};
  Action action{};
  unsigned row=0, group=0;
  Clock::time_point until;
};
struct Bridge {
  std::mutex mutex;
  Capture current;
  std::atomic<uint32_t> serial{0};
  std::atomic<uint32_t> pending{0};
  Request mouse;
  std::string mission, difficulty;
  CombatHud paused;
  Clock::time_point departing{};
  unsigned mission_index=0;
  unsigned overlay_grace=0;
  std::atomic<bool> split{false};
};
inline Bridge bridge;
inline thread_local Binding binding;
inline thread_local uint32_t bound_serial=0;
inline const bool trace=std::getenv("EDF_STYLE_TRACE")!=nullptr;

// The lifetime of a text pointer is the retail call. A previous window's
// address can be recycled before the next line, particularly during loading.
// Only access a current binding, with committed pages, inside the hook.
inline bool Mapped(const GuestMemory& m,uint32_t p,size_t bytes) {
  if (p<0x10000 || !bytes || uint64_t(p)+bytes>0xc0000000ull) return false;
  MEMORY_BASIC_INFORMATION info{};
  auto* start=m.Ptr(p);
  if(!VirtualQuery(start,&info,sizeof(info)) || info.State!=MEM_COMMIT ||
     info.Protect&(PAGE_NOACCESS|PAGE_GUARD)) return false;
  return start+bytes<=static_cast<unsigned char*>(info.BaseAddress)+info.RegionSize;
}
inline bool Object(const GuestMemory& m,uint32_t p,uint32_t bytes) {
  return GuestMemory::Heap(p,bytes) && Mapped(m,p,bytes);
}
inline uint32_t Selection(uint32_t type) {
  switch(type) {
    case Results:return 208;
    case Confirm:return 416;
    case PlayerSettings:return 472;
    case Difficulty:return 272;
    case Weapons:return 276;
    case Defeat:case Versus:case Save:case Load:
    case Equipment:case Title:case Hq:case Pause:case Settings:case Mission:return 264;
    default:return 0;
  }
}
inline bool Active(const GuestMemory& m,uint32_t w) {
  return m.U32(w+100)==3 && m.U32(w+96) && m.U32(w+116) &&
         m.U8(w+108) && m.U8(w+109) && !m.U8(w+110);
}
inline void Bind(uint8_t* base,uint32_t window) {
  binding={};
  if(!installed.load(std::memory_order_relaxed) || !base) return;
  GuestMemory m(base);
  if(!Object(m,window,120)) return;
  auto type=m.U32(window);
  // PadAssign is shared by the startup screen and the second local pad.
  // The constructor (8218D008) stores its seat at +200. Leave all secondary
  // assignment prompts and their original controller handling visible.
  if(type==Start && (!Object(m,window,232) || m.U32(window+200)!=0)) {
    std::lock_guard lock(bridge.mutex);
    bridge.current.hide=true;
    return;
  }
  const uint32_t offset=Selection(type);
  if(offset && !Mapped(m,window+offset,type==Weapons?16:4)) return;
  bound_serial=bridge.serial.load(std::memory_order_acquire);
  binding={window,type,offset?m.U32(window+offset):0,0,0,Active(m,window)};
  if(type==Results && binding.active) {
    // The rewards window is still interactive if the soldier collected
    // nothing. No text events are generated for an empty rewards list.
    std::lock_guard lock(bridge.mutex);
    auto& panes=bridge.current.panes;
    if((panes.empty() || panes.back().window.address!=window) && panes.size()<32)
      panes.push_back({binding,{}});
  } else if(type==PlayerSettings) {
    if(!Object(m,window,496) || m.U32(window+492)!=1) {binding.group=2;return;}
    binding.group=m.U32(window+212);
  } else if(type==Weapons) {
    binding.group=m.U32(window+272);
    binding.scroll=m.F32(window+288);
  }
}
inline std::string ReadText(const GuestMemory& m,uint32_t address) {
  if(!address || address&1 || address<0x10000 || address>=0xc0000000) return {};
  wchar_t buffer[1024];
  unsigned used=0;
  bool space=false;
  for(unsigned i=0;i<std::size(buffer);++i) {
    const uint32_t p=address+i*2;
    if((!i || !(p&4095u)) && !Mapped(m,p,2)) return {};
    const auto ch=m.U16(p);
    if(!ch) break;
    if(ch<=32) {space=used!=0;continue;}
    if(space) buffer[used++]=L' ';
    buffer[used++]=wchar_t(ch);
    space=false;
  }
  if(!used) return {};
  char utf8[3*std::size(buffer)];
  auto size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,buffer,int(used),utf8,int(sizeof(utf8)),nullptr,nullptr);
  return size>0 ? std::string(utf8,size) : std::string{};
}
inline void Text(uint8_t* base,uint32_t address,uint32_t color,double x,double y) {
  if(!installed.load(std::memory_order_relaxed) || !base || !std::isfinite(x) || !std::isfinite(y) ||
     std::abs(x)>32767 || std::abs(y)>32767 || color==0xff000000u || !(color>>24)) return;
  // Weapon text has a four-pass black outline. It is emitted independently
  // from the window graph, including underneath the pause menu.
  const bool gun=(int(x)==288 && (int(y)==242 || int(y)==274));
  if(!gun && (!binding.address || bound_serial!=bridge.serial.load(std::memory_order_acquire))) return;
  auto label=ReadText(GuestMemory(base),address);
  if(label.empty()) return;
  std::lock_guard lock(bridge.mutex);
  auto& capture=bridge.current;
  if(gun) {
    if(int(y)==242) capture.weapon=std::move(label);
    else capture.rounds=std::move(label);
    return;
  }
  auto& panes=capture.panes;
  if(panes.empty() || panes.back().window.address!=binding.address) {
    if(panes.size()>=32) { capture.hide=true; return; }
    panes.push_back({binding,{}});
  }
  auto& lines=panes.back().lines;
  if(lines.size()>=512) { capture.hide=true; return; }
  lines.push_back({std::move(label),int(std::lround(x)),int(std::lround(y)),color==0xff303030u});
}

inline void Queue(const Screen& screen,unsigned row,Action action) {
  if(!screen.interactive || !screen.window || row>=screen.count || row>=screen.choices.size() ||
     (screen.disabled[row] && action!=Action::Cancel && action!=Action::Left && action!=Action::Right)) return;
  std::lock_guard lock(bridge.mutex);
  if(action==Action::Focus && bridge.pending.load() && bridge.mouse.action!=Action::Focus) return;
  auto index=screen.first+row;
  if(screen.page==Page::kPlayerSettings) {
    // Each scheme skips the other's binding slots in the native array.
    if(screen.group && index>=10) index+=7;
    else if(!screen.group && index>=6) index+=4;
    if(action==Action::Cancel && index>=6 && index<17) {
      // B on a binding slot reassigns the action. Route a mouse "Back"
      // through the actual Return row instead.
      index=18;
      action=Action::Accept;
    }
  }
  bridge.mouse={screen.window,screen.page,action,index,screen.group,Clock::now()+540ms};
  bridge.pending.store(screen.window,std::memory_order_release);
}
// PadAssign polls the raw Start edge rather than the window's A/B events.
// For the initial prompt only, supply the edge to the first pad for the
// duration of its update. Secondary controller assignment stays physical.
inline uint32_t StartEdge(uint8_t* base,uint32_t window) {
  if(!base || !window || bridge.pending.load(std::memory_order_acquire)!=window) return 0;
  std::lock_guard lock(bridge.mutex);
  const auto& request=bridge.mouse;
  if(!bridge.pending.load() || request.window!=window || request.page!=Page::kStart ||
     request.action!=Action::Accept || Clock::now()>request.until) return 0;
  bridge.pending.store(0,std::memory_order_release);
  const GuestMemory m(base);
  if(!Object(m,window,232) || m.U32(window)!=Start || !Active(m,window) ||
     m.U32(window+200) || m.U32(window+228)) return 0;
  const auto pad=m.U32(0x82578640);
  if(!Object(m,pad,368) || m.U8(pad+153)) return 0;
  return pad+153;
}
inline void Input(uint8_t* base,uint32_t out,uint32_t window) {
  if(!out || !window || bridge.pending.load(std::memory_order_acquire)!=window) return;
  std::lock_guard lock(bridge.mutex);
  const auto& request=bridge.mouse;
  if(request.window!=window || bridge.pending.load()!=window) return;
  const auto clear=[] {bridge.pending.store(0,std::memory_order_release);};
  const GuestMemory m(base);
  if(Clock::now()>request.until || !Object(m,window,120) || !Active(m,window))
    return clear();
  const auto type=m.U32(window),offset=Selection(type);
  if(!offset || !Mapped(m,window+offset,4)) return clear();
  const uint32_t selected=m.U32(window+offset);
  if(selected>1024 || request.row>1024 || (type==Weapons && m.U32(window+272)!=request.group) ||
     (type==PlayerSettings && (!Object(m,window,496) || m.U32(window+492)!=1 ||
       m.U32(window+212)!=request.group))) return clear();
  // Let a physical device win if a click and a real button arrive together.
  if(m.U32(out) || m.U32(out+4)) return clear();
  unsigned key;
  if(request.action==Action::Up) key=4;
  else if(request.action==Action::Down) key=5;
  else if(request.action==Action::Cancel) key=1;
  else if(selected!=request.row) {
    // Navigate through the same code paths as the D-pad so that enabled rows,
    // scrolling, previews and dependencies are always updated by the game.
    m.W8(out+(request.row>selected?5:4),1);
    return;
  } else if(request.action==Action::Left) key=7;
  else if(request.action==Action::Right) key=6;
  else if(request.action==Action::Accept) key=0;
  else return clear();
  m.W8(out+key,1);
  clear();
}

// The title heap is only visited while an actual on-foot weapon HUD is
// being drawn. The display thread receives numbers and strings exclusively.
inline bool Health(const GuestMemory& m,CombatHud& hud) {
  auto manager=m.U32(0x82578720);
  if(!Object(m,manager,4)) return false;
  auto factions=m.U32(manager);
  if(!Object(m,factions,40)) return false;
  uint32_t node=m.U32(factions);
  for(unsigned i=0;i<192 && node>=608;++i) {
    uint32_t soldier=node-608;
    if(!Object(m,soldier,628)) break;
    if(m.U32(soldier)==0x8200479c && m.U32(soldier+492)==0) {
      if(!Object(m,soldier,1772) || m.U32(soldier+1768)) return false;
      const float hp=m.F32(soldier+592),max=m.F32(soldier+596);
      if(!std::isfinite(hp) || !std::isfinite(max) || max<1 || max>1.e8f) return false;
      hud.max_hp=int(std::ceil(max));
      hud.hp=int(std::ceil(std::clamp(hp,0.f,max)));
      return true;
    }
    const auto next=m.U32(node);
    if(next==node) break;
    node=next;
  }
  return false;
}
inline std::optional<Screen> Hud(uint8_t* base,Capture& frame) {
  if(bridge.split || (frame.weapon.empty() && frame.rounds.empty())) return {};
  auto wing=wing::ReadHud();
  if(!wing.active && (frame.weapon.empty() || frame.rounds.empty())) return {};
  Screen s;
  s.page=Page::kHud;
  s.count=1;
  auto& h=s.hud;
  if(!Health(GuestMemory(base),h)) return {};
  h.weapon=std::move(frame.weapon);
  h.rounds=std::move(frame.rounds);
  const auto* begin=h.rounds.data();
  const auto* end=begin+h.rounds.size();
  auto [sep,ec]=std::from_chars(begin,end,h.ammo);
  if(ec==std::errc{} && sep!=end && *sep=='/') std::from_chars(sep+1,end,h.capacity);
  if(wing.active) {
    h.wing=true;
    h.energy=std::clamp(wing.energy,0.f,1.f);
    h.emergency=wing.emergency;
    h.flying=wing.flying;
    if(!wing.weapon.empty()) {
      h.weapon=std::move(wing.weapon);
      h.ammo=wing.ammo;
      h.capacity=wing.capacity;
      h.rounds=std::to_string(h.ammo)+"/"+std::to_string(h.capacity);
    }
  }
  return s;
}

inline std::optional<Screen> Compose(Capture& capture) {
  if(capture.hide || capture.panes.empty()) return {};
  auto pane=[&](uint32_t type,bool active=false)->const Pane* {
    for(auto p=capture.panes.rbegin();p!=capture.panes.rend();++p)
      if(p->window.type==type && (!active || p->window.active)) return &*p;
    return nullptr;
  };
  // Opening or closing windows still render for several guest ticks after
  // releasing the pad. Keep the same presentation until their last draw.
  // Never cover an unrecognized foreground dialog with its parent menu.
  for(const auto& other:capture.panes) {
    const auto type=other.window.type;
    if(!Selection(type) && type!=Start && type!=TitleBar && type!=Status &&
       type!=HqInfo && type!=SaveInfo && type!=WeaponInfo && type!=Briefing) return {};
  }
  const Pane* p=nullptr;
  for(bool active:{true,false}) {
    for(auto type:{Confirm,PlayerSettings,Settings,Weapons,Difficulty,Equipment,Mission,
                   Pause,Defeat,Results,Save,Load,Versus,Hq,Title,Start}) {
      if((p=pane(type,active))) break;
    }
    if(p) break;
  }
  if(!p) return {};
  const auto& lines=p->lines;
  const auto& w=p->window;
  if((lines.empty() && w.type!=Results) || (w.index>1024 && w.type!=Confirm)) return {};
  unsigned cursor=w.index;
  Screen s;
  s.wing=wing::Selected();
  s.art=Backdrop::kCampaign;
  s.count=0;
  s.window=w.address;
  s.interactive=w.active;
  auto title=[&](std::string fallback) {
    auto* bar=pane(TitleBar);
    return bar && !bar->lines.empty()?bar->lines[0].text:fallback;
  };
  auto add=[&](const Line& line,Icon icon,std::string hint={}) {
    if(s.count>=s.choices.size()) return;
    s.disabled[s.count]=line.disabled;
    s.choices[s.count++]={icon,line.text,std::move(hint)};
  };
  auto list=[&](const std::vector<Line>& rows,Icon icon,unsigned selected) {
    if(rows.empty() || selected>=rows.size()) return false;
    constexpr unsigned per_page=6;
    s.total=unsigned(rows.size());
    s.first=s.total>per_page && selected>=per_page/2 ?
      std::min(selected-per_page/2,s.total-per_page):0;
    for(unsigned i=s.first;i<std::min(s.total,s.first+per_page);++i) add(rows[i],icon);
    return true;
  };
  const auto clean=[](const Line& line) {
    auto name=line.text;
    if(auto dot=name.find('.');dot!=std::string::npos && dot<=3 && dot>0) {
      std::string number=name.substr(0,dot);
      name=(number.size()==1?"0":"")+number+"   "+name.substr(dot+1);
    }
    return name;
  };
  switch(w.type) {
    case Start:
      s.page=Page::kStart;
      s.title=lines.front().text;
      s.count=1;
      return s;
    case Confirm:
      if(lines.size()==1) {
        s.page=Page::kNotice;
        s.info=lines[0].text;
        s.count=1;
        s.interactive=false;
        return s;
      }
      if(lines.size()<2 || lines.size()>5) return {};
      s.page=Page::kConfirm;
      s.title="Confirm";
      s.info=lines[0].text;
      for(unsigned i=1;i<lines.size();++i) add(lines[i],i==1?Icon::kCheck:Icon::kLeave);
      break;
    case Title: {
      if(lines.size()!=4) return {};
      s.page=Page::kTitle;
      s.title="Main Menu";
      static constexpr Icon icons[]={Icon::kPlus,Icon::kArrow,Icon::kSquad,Icon::kStorage};
      for(unsigned i=0;i<lines.size();++i) add(lines[i],icons[i]);
      s.art=w.index==2?Backdrop::kSquad:Backdrop::kStreet;
      break;
    }
    case Defeat:
      if(lines.size()!=2) return {};
      s.page=Page::kDefeat;
      s.title=title("Mission Failed");
      s.art=Backdrop::kStreet;
      add(lines[0],Icon::kAim);
      add(lines[1],Icon::kLeave);
      break;
    case Results: {
      // EDF's cursor here is the first visible record. Reward names and
      // bonus flags already include the game's own localization.
      if(w.index>lines.size()) return {};
      s.page=Page::kResults;
      s.art=Backdrop::kSquad;
      s.title=title("Mission Results");
      s.count=1;
      s.choices[0]={Icon::kCheck,"Continue"};
      s.total=unsigned(lines.size());
      s.first=w.index;
      for(unsigned i=w.index;i<std::min(w.index+15,s.total);++i) s.rewards.push_back(lines[i].text);
      break;
    }
    case Save: case Load: {
      if(lines.size()!=8) return {};
      s.title=title(w.type==Save?"Save Game":"Load Game");
      s.page=Page::kStorage;
      s.art=Backdrop::kStreet;
      for(const auto& l:lines) add(l,Icon::kStorage);
      if(auto* info=pane(SaveInfo)) {
        if(info->lines.size()!=s.stats.size()) return {};
        for(unsigned i=0;i<s.stats.size();++i) s.stats[i]=info->lines[i].text;
      }
      break;
    }
    case Versus: {
      if(lines.size()!=10) return {};
      s.page=Page::kVersus;
      s.title=title("Battle Mode");
      s.art=Backdrop::kSquad;
      static constexpr Icon icons[]={Icon::kAim,Icon::kWeapon,Icon::kTrooper,Icon::kGear,
                                     Icon::kMap,Icon::kGear,Icon::kLeave};
      for(unsigned i=0;i<7;++i) add(lines[i],icons[i]);
      for(unsigned i=0;i<3;++i) {
        if(std::abs(lines[i+7].y-lines[i+2].y)>2) return {};
        s.choices[i+2].value=lines[i+7].text;
      }
      break;
    }
    case Hq: {
      if(lines.size()!=5) return {};
      s.page=Page::kHeadquarters;
      s.title=title("EDF Headquarters");
      static constexpr Icon icons[]={Icon::kAim,Icon::kWeapon,Icon::kStorage,Icon::kGear,Icon::kLeave};
      for(unsigned i=0;i<lines.size();++i) add(lines[i],icons[i]);
      if(auto* tips=pane(HqInfo);tips && !tips->lines.empty() && w.index<s.count)
        s.choices[w.index].hint=tips->lines.front().text;
      if(auto* details=pane(Status))
        for(unsigned i=0;i<std::min(details->lines.size(),s.stats.size());++i) s.stats[i]=details->lines[i].text;
      if(s.wing && w.index==1) s.choices[1].hint="Edit Ranger weapons here. Use Select Class to change Wing Diver equipment.";
      s.art=w.index==1?Backdrop::kSquad:w.index==3?Backdrop::kSkyline:Backdrop::kCampaign;
      break;
    }
    case Difficulty:
    case Mission: {
      const auto* mission=pane(Mission);
      if(!mission || mission->window.index>=mission->lines.size()) return {};
      const auto index=mission->window.index;
      s.mission=clean(mission->lines[index]);
      s.mission_index=index;
      s.art=Backdrop::kStreet;
      if(auto* description=pane(Briefing)) {
        for(const auto& line:description->lines) {
          if(!s.info.empty()) s.info+=" ";
          s.info+=line.text;
        }
      }
      if(w.type==Mission) {
        s.page=Page::kMission;
        s.title=title("Mission Selection");
        if(!list(lines,Icon::kMap,w.index)) return {};
        for(unsigned i=0;i<s.count;++i) s.choices[i].label=clean(lines[s.first+i]);
      } else {
        s.page=Page::kDifficulty;
        s.title="Select Difficulty";
        if(!list(lines,Icon::kMedal,w.index)) return {};
      }
      break;
    }
    case Equipment: {
      s.page=Page::kEquipment;
      s.title=title("Select Equipment");
      s.art=Backdrop::kSquad;
      for(const auto& line:lines) {
        if(line.x<8) {s.category=line.text;continue;}
        if(line.text==":") continue;
        if(line.x>140 && s.count) s.choices[s.count-1].value=line.text;
        else add(line,Icon::kWeapon);
      }
      if(s.count<2 || s.count>=s.choices.size()) return {};
      s.choices[s.count-1].icon=Icon::kLeave;
      if(s.wing) s.detail="These weapons apply to Ranger only.";
      break;
    }
    case Weapons: {
      s.page=Page::kWeapons;
      s.group=w.group;
      s.art=Backdrop::kSquad;
      unsigned group=0;
      if(w.group>=s.categories.size() || !std::isfinite(w.scroll)) return {};
      const float column=20.f+381.5f*w.group-w.scroll;
      std::vector<Line> weapons;
      for(const auto& l:lines) {
        if(l.y==4 && group<s.categories.size()) s.categories[group++]=l.text;
        else if(std::abs(float(l.x)-column)<4) weapons.push_back(l);
      }
      if(group!=s.categories.size()) return {};
      s.title=s.categories[w.group];
      if(weapons.empty()) {
        s.disabled[0]=true;
        s.choices[0]={Icon::kWeapon,"No weapons found"};
        s.count=1;
      } else if(!list(weapons,Icon::kWeapon,w.index)) return {};
      if(auto* d=pane(WeaponInfo)) {
        unsigned i=0;
        for(const auto& line:d->lines) {
          if(line.x==0 && i<s.stats.size()) {
            // Some descriptions pack Range on the same native line as
            // Capacity. Preserve both values in separate rows.
            const auto range=line.text.find(" Range:");
            s.stats[i++]=line.text.substr(0,range);
            if(range!=std::string::npos && i<s.stats.size())
              s.stats[i++]=line.text.substr(range+1);
          }
          else {
            if(!s.info.empty()) s.info+=" ";
            s.info+=line.text;
          }
        }
      }
      if(s.wing) s.detail="These weapons apply to Ranger only.";
      break;
    }
    case PlayerSettings: {
      if(w.group>1 || w.index>18) return {}; // Two simultaneous local pads use the original two-column UI.
      const unsigned bindings=w.group?4:7, options=bindings+8;
      if(lines.size()!=options*2+1) return {};
      if((w.group && w.index>=10 && w.index<17) || (!w.group && w.index>=6 && w.index<10)) return {};
      if(w.group && cursor>=17) cursor-=7;
      if(!w.group && cursor>=10) cursor-=4;
      s.page=Page::kPlayerSettings;
      s.art=Backdrop::kSkyline;
      s.group=w.group;
      s.title=lines[0].text;
      s.category=lines[options+1].text;
      std::vector<Line> labels(lines.begin()+1,lines.begin()+1+options);
      // The retail renderer emits Return before Default Settings, even
      // though the D-pad visits the rows in ascending Y order.
      std::sort(labels.begin(),labels.end(),[](const Line& a,const Line& b){return a.y<b.y;});
      if(!list(labels,Icon::kGear,cursor)) return {};
      for(unsigned i=0;i<options;++i) {
        auto value=std::find_if(lines.begin()+options+2,lines.end(),
                                [&](const auto& l){return l.y==labels[i].y;});
        if(i+1<options && value==lines.end()) return {};
        if(i==5) s.info=value->text;
        if(i>=6 && i<options-2) {
          s.stats[i-6]=labels[i].text;
          s.categories[i-6]=value->text;
        }
        if(i<s.first || i>=s.first+s.count) continue;
        auto& row=s.choices[i-s.first];
        if(i+1==options) row.icon=Icon::kLeave;
        else if(i+2==options) row.hint="Restore the original controller settings.";
        else {
          row.value=value->text;
          if(i>=6) {
            row.icon=Icon::kAim;
            row.hint="Press the controller button you want to assign.";
          }
        }
      }
      break;
    }
    case Settings:
    case Pause: {
      if(lines.size()<2) return {};
      s.page=w.type==Pause?Page::kPause:Page::kSettings;
      s.title=lines[0].text;
      s.art=Backdrop::kSkyline;
      for(unsigned i=1;i<lines.size();++i) {
        const auto& l=lines[i];
        if(l.x>180 && s.count) s.choices[s.count-1].value=l.text;
        else {
          if(s.count>=s.choices.size()) return {};
          auto icon=Icon::kGear;
          if(w.type==Pause) icon=i==1?Icon::kArrow:i==2?Icon::kAim:i==3?Icon::kLeave:Icon::kGear;
          else if(i+1==lines.size()) icon=Icon::kLeave;
          add(l,icon);
        }
      }
      break;
    }
    default:return {};
  }
  if(!s.count || cursor<s.first || cursor-s.first>=s.count) return {};
  s.selected=cursor-s.first;
  return s;
}
inline void Trace(const Capture& capture,const std::optional<Screen>& page) {
  if(!trace) return;
  static std::string previous;
  std::string current;
  for(const auto& pane:capture.panes) {
    if(pane.lines.empty()) continue;
    const auto& w=pane.window;
    current+=std::format(" {:#x}{}[{}:{}] {} x{}",w.type,w.active?"*":"",w.group,w.index,
                         pane.lines.front().text.substr(0,28),pane.lines.size());
  }
  if(page) current+=std::format(" -> {} {}/{}",page->title,page->selected,page->count);
  if(current!=previous) {
    previous=current;
    REXLOG_INFO("EDF window graph:{}",current);
    for(const auto& pane:capture.panes) {
      const auto type=pane.window.type;
      if(type==HqInfo || type==Status || type==Start || type==TitleBar || type==Briefing ||
         type==WeaponInfo || Selection(type) || !pane.window.active) continue;
      std::string lines;
      for(const auto& line:pane.lines) {
        lines+=std::format(" ({},{}) {}",line.x,line.y,line.text.substr(0,80));
        if(lines.size()>2304) break;
      }
      REXLOG_INFO("EDF window lines {:#x}:{}",type,lines);
    }
  }
}
inline void AddSquad(Screen& screen) {
  auto& session=net::ClientSession::Global();
  // Avoid copying the actor and diagnostic snapshots on the frame thread.
  static thread_local net::WorldSnapshot world;
  static thread_local uint64_t generation=0,epoch=0;
  static thread_local uint16_t local=0;
  uint64_t now=0;
  screen.connected=session.connected(now);
  if(!screen.connected || now!=epoch) {
    if(generation) world={};
    generation=0;
    epoch=now;
    local=0;
    if(!screen.connected) return;
  }
  session.CopySnapshotIfNew(generation,world,local);
  if(world.host_mission!=0xffff) screen.host_mission=world.host_mission;
  auto name=[](const net::PlayerState& p) {
    std::string result=p.name.empty()?"Teammate":p.name;
    for(auto& ch:result) if(static_cast<unsigned char>(ch)<32 || ch==127) ch=' ';
    return result;
  };
  if(screen.page==Page::kLobby && !world.players.empty()) {
    // Snapshots put the local player first, which is different on each
    // machine. Seat order (or ascending IDs before assignment) is stable.
    auto order=[](const net::PlayerState& p) {
      const unsigned rank=p.pilot.seat==net::PilotSeat::kHost?0:p.pilot.seat==net::PilotSeat::kGuest?2:1;
      return std::pair(rank,p.id);
    };
    auto [first,last]=std::minmax_element(world.players.begin(),world.players.end(),
        [&](const auto& a,const auto& b){return order(a)<order(b);});
    auto row=[&](unsigned i,const net::PlayerState& p) {
      screen.stats[i]=name(p);
      if(p.pilot.seat!=net::PilotSeat::kNone)
        screen.stats[i+1]=p.pilot.wing_diver?"Wing Diver":"Ranger";
      else if(p.id==local) screen.stats[i+1]=screen.wing?"Wing Diver":"Ranger";
      else screen.stats[i+1]="Class pending";
      screen.stats[i+2]=screen.host_mission && p.active?"In mission":"In lobby";
      if(p.id==local) screen.stats[i+3]="YOU";
    };
    row(first->pilot.seat==net::PilotSeat::kGuest?4:0,*first);
    if(first!=last) row(4,*last);
  }
  for(const auto& p:world.players) {
    if(!p.active || p.id==local) continue;
    auto& h=screen.hud;
    h.ally=name(p);
    if(p.pilot.seat!=net::PilotSeat::kNone) h.ally_class=p.pilot.wing_diver?"Wing Diver":"Ranger";
    if(p.health_valid && p.max_health) {h.ally_hp=p.health;h.ally_max=p.max_health;}
    break;
  }
}
inline void FrontendVisible() {
  std::lock_guard lock(bridge.mutex);
  bridge.current.frontend=true;
  bridge.overlay_grace=0;
  MarkVisible(true);
}
inline void SetSplit(bool split) {
  std::lock_guard lock(bridge.mutex);
  bridge.split=split;
}
}  // namespace edf::front::retail

namespace edf::front {
void RetailPointer(const Screen& screen,unsigned row,Action action) {
  retail::Queue(screen,row,action);
}
void RetailLoading(uint8_t* base) {
  if(!base || !installed.load(std::memory_order_relaxed)) return;
  // End-frame is also used for movies. Match the loading loop's own test
  // in sub_8216EBC0 and leave all title/cinematic frames undisturbed.
  const console::GuestMemory m(base);
  const auto core=m.U32(0x8257c030);
  const bool busy=retail::Object(m,core,2264) && (m.U8(core+2261) || m.U8(core+2262));
  const bool spinner=m.U8(0x82578e75)!=0;
  if(retail::trace) {
    static thread_local int previous=-1;
    const int state=int(busy)+2*int(spinner);
    if(previous!=state) {
      previous=state;
      REXLOG_INFO("EDF tutorial presenter: busy={} spinner={}",busy,spinner);
    }
  }
  if(!spinner && !busy) return;
  std::lock_guard lock(retail::bridge.mutex);
  if(!retail::bridge.mission.empty()) retail::bridge.current.loading=true;
}
void RetailEndFrame(uint8_t* base) {
  if(!base || !installed.load(std::memory_order_relaxed)) return;
  auto& bridge=retail::bridge;
  retail::Capture frame;
  {
    std::lock_guard lock(bridge.mutex);
    std::swap(frame,bridge.current);
    bridge.serial.fetch_add(1,std::memory_order_release);
  }
  if(frame.hide) {
    bridge.pending.store(0,std::memory_order_release);
    MarkVisible(false);
    return;
  }
  if(frame.frontend) return;
  auto page=retail::Compose(frame);
  retail::Trace(frame,page);
  if(!page && (frame.panes.empty() || (!frame.weapon.empty() && !frame.rounds.empty() &&
      std::none_of(frame.panes.begin(),frame.panes.end(),[](const auto& p){return p.window.active;}))))
    page=retail::Hud(base,frame);
  else if(page && page->page==Page::kPause) {
    if(auto paused=retail::Hud(base,frame)) page->hud=std::move(paused->hud);
  }
  {
    std::lock_guard lock(bridge.mutex);
    if(page && (page->page==Page::kHeadquarters || page->page==Page::kTitle)) {
      bridge.paused={};
      bridge.departing={};
      bridge.mission.clear();
      bridge.difficulty.clear();
    }
    if(page && page->interactive && page->page==Page::kMission) {
      bridge.mission=page->mission;
      bridge.departing={};
      bridge.difficulty.clear();
    }
    if(page && page->interactive && page->page==Page::kDifficulty) {
      bridge.mission=page->mission;
      bridge.difficulty=page->choices[page->selected].label;
      bridge.mission_index=page->mission_index;
      bridge.departing=retail::Clock::now()+std::chrono::milliseconds(1650);
    }
    if(page && (page->page==Page::kResults || page->page==Page::kDefeat)) {
      page->status=bridge.mission;
      page->detail=bridge.difficulty;
    }
    // Flight snapshots expire after 300 ms without a simulation tick.
    // Pause stops those ticks, so preserve the last displayed equipment.
    if(page && page->page==Page::kHud) {
      if(page->hud.wing) bridge.paused=page->hud;
      else if(bridge.paused.wing) {
        if(!wing::Selected()) bridge.paused={};
        else {
          // The display thread can present during an expensive world step.
          // Retain the last suit reading while keeping live armor values.
          const auto hp=page->hud.hp,max_hp=page->hud.max_hp;
          page->hud=bridge.paused;
          page->hud.hp=hp;
          page->hud.max_hp=max_hp;
        }
      }
    }
    if(page && page->page==Page::kPause) {
      if(bridge.paused.wing && !bridge.split && wing::Selected()) page->hud=bridge.paused;
      page->mission=bridge.mission;
      page->detail=bridge.difficulty;
    }
    // The HQ world map remains on the backbuffer briefly after the
    // difficulty dialog closes. Cover that gap until the first tutorial.
    const bool departing=bridge.departing>retail::Clock::now();
    if((frame.loading || departing) && !page && frame.panes.empty()) {
      if(bridge.paused.wing) bridge.paused={};
      if(frame.loading) bridge.departing={};
      page.emplace();
      page->page=frame.loading?Page::kLoading:Page::kDeploying;
      page->art=Backdrop::kStreet;
      page->wing=wing::Selected();
      page->mission_index=bridge.mission_index;
      if(page->wing && !frame.loading) {
        page->stats[0]=wing::WeaponName(0);
        page->stats[1]=wing::WeaponName(1);
      }
      page->count=1;
      page->mission=bridge.mission;
      page->detail=bridge.difficulty;
    }
    // A single long frame must not expose the Ranger text underneath the
    // flight HUD. Retire overlays on actual guest presents with no HUD.
    if(page) bridge.overlay_grace=page->page==Page::kHud || page->page==Page::kLoading?3:0;
    else if(bridge.overlay_grace && --bridge.overlay_grace==0) MarkVisible(false);
    if(bridge.pending.load() && (!page || page->window!=bridge.mouse.window ||
        page->page!=bridge.mouse.page || retail::Clock::now()>bridge.mouse.until))
      bridge.pending.store(0,std::memory_order_release);
  }
  if(!page) return;
  retail::AddSquad(*page);
  PublishScreen(std::move(*page));
  MarkVisible(true);
}
} // namespace edf::front
