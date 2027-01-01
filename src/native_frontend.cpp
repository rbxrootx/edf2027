// Extend EDF's PlayerNumSelect at the point the mission BVM requests it.
// The game owns input, audio cues, local pad assignment and the result.
#include "native_invite_clipboard.h"
#include "native_frontend.h"
#include <rex/hook.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include "console/console_guest.h"

REXCVAR_DEFINE_BOOL(edf_remaster, true, "EDF2027/Graphics",
    "Use enhanced scene filtering and color processing before the HUD");

#if defined(EDF2027_BUILD_MULTIPLAYER) && defined(_WIN32)
#include "operations_screen.h"
#include "native_graphics/native_dxr.h"
#include "native_graphics/native_dlss.h"
#include "retail_menu.h"
#include "wing_loadout_menu.h"
#include "multiplayer/client_input.h"
#include "multiplayer/client_session.h"
#include "multiplayer/game_room.h"

#include <array>
#include <cmath>
#include <chrono>
#include <string>

REX_EXTERN(__imp__sub_821ADCE8);
REX_EXTERN(__imp__sub_820C1D28);
REX_HOOK_RAW(sub_820C1D28) {
  edf::front::retail::Bind(base,ctx.r3.u32);
  __imp__sub_820C1D28(ctx,base);
}
static void ObserveText(uint8_t* base,uint32_t address,uint32_t color,double x,double y) {
  edf::front::retail::Text(base,address,color,x,y);
}
REX_HOOK_RAW(sub_821ADCE8) {
  ObserveText(base,ctx.r7.u32,ctx.r6.u32,ctx.f1.f64,ctx.f2.f64);
  __imp__sub_821ADCE8(ctx,base);
}
REX_EXTERN(__imp__sub_8218C888);
REX_HOOK_RAW(sub_8218C888) {
  const auto edge=edf::front::retail::StartEdge(base,ctx.r3.u32);
  if(edge) edf::console::GuestMemory(base).W8(edge,1);
  __imp__sub_8218C888(ctx,base);
  if(edge) {
    const edf::console::GuestMemory m(base);
    if(m.U32(0x82578640)==edge-153 && edf::front::retail::Mapped(m,edge,1)) m.W8(edge,0);
  }
}
REX_EXTERN(__imp__sub_82184278);
REX_EXTERN(__imp__sub_821845B8);
REX_EXTERN(__imp__sub_82184800);
REX_EXTERN(sub_820C1F08);
REX_EXTERN(__imp__sub_820C1F08);
REX_EXTERN(sub_820A0E88);
REX_EXTERN(sub_82124CA8);
REX_EXTERN(sub_820A0858);
namespace {
using edf::console::GuestCalls;
using edf::console::GuestMemory;
using edf::front::Page;
using edf::front::Action;
using edf::front::Screen;
using edf::front::Backdrop;
using edf::front::Icon;
constexpr uint32_t kSelection = 280, kAnimation = 352;
using edf::net::ClientSession;
using edf::net::ClientState;
using edf::net::Invite;
using edf::net::RelayBridge;
struct Frontend {
  Page page = Page::kPlay;
  uint16_t held = 0;
  uint32_t object = 0;
  bool hosting = false;
  Invite invite{};
  std::string notice;
  unsigned index = 0;
  bool via_tools = false;
  edf::front::LoadoutMenu loadout;
};
Frontend frontend;  // Owned by the menu update thread.
thread_local uint32_t mouse_confirm = 0, mouse_cancel = 0;

bool GearLocked() {
  return ClientSession::Global().connected() || edf::wing::ReadHud().active;
}
unsigned RowCount() {
  switch(frontend.page) {
    case Page::kPlay:return 5;
    case Page::kGraphics:return 6;
    case Page::kClass: case Page::kMap:return 3;
    case Page::kWingWeapons:return frontend.loadout.Count();
    default:return 2;
  }
}
Screen Labels() {
  const auto& f=frontend;
  Screen v;
  v.page=f.page;
  v.wing=edf::wing::Selected();
  v.selected=f.index;
  edf::front::retail::AddSquad(v);
  v.message=f.notice;
  v.art=Backdrop::kSquad;
  const bool relay=!f.invite.relay_ticket.empty();
  const auto address=f.invite.address.Text();
  // Retain the DNS suffix and UDP port when the address spans two lines.
  // The full endpoint stays in Invite, and a ticket never enters the view.
  const auto display=address.size()<=49 ? address : address.substr(0,18)+"..."+address.substr(address.size()-28);
  auto& rows=v.choices;
  switch(f.page) {
    case Page::kPlay: {
      v.title="Select Mode";
      v.count=5;
      rows[0]={Icon::kAim,v.connected?"Continue Online":"Campaign",
               v.connected?"Return to mission select with your squad.":"Fight the Ravagers in the single-player campaign."};
      rows[1]={Icon::kSquad,v.connected?"Squad Lobby":"Multiplayer",
               v.connected?"View your squad or leave the room.":"Play online or use split screen on this PC."};
      rows[2]={Icon::kMap,"Map Lab","Edit the battlefield or play a custom city mission."};
      rows[3]={Icon::kDisplay,"Graphics","Choose how EDF renders the city."};
      rows[4]={v.wing?Icon::kWings:Icon::kTrooper,"Class","Choose your soldier before deploying.",v.wing?"Wing Diver":"Ranger"};
      v.art=v.selected<4?Backdrop(v.selected):Backdrop::kSquad;
      break;
    }
    case Page::kCoop:
      v.category="SELECT MODE";
      v.title="Multiplayer";
      rows[0]={Icon::kGlobe,"Online Co-op","Fight together on two PCs, each with a full screen."};
      rows[1]={Icon::kSplit,"Split Screen","Connect a second controller to play on this PC."};
      break;
    case Page::kOnline:
      v.category="MULTIPLAYER";
      v.title="Online Co-op";
      rows[0]={Icon::kPlus,"Host Game","Create a private room and invite a friend."};
      rows[1]={Icon::kArrow,"Join Game","Connect using the link from your host."};
      v.status="Two players";
      v.detail="Use the same build, mods, mission and difficulty.";
      if(v.wing) {
        v.stats[0]=edf::wing::WeaponName(0);
        v.stats[1]=edf::wing::WeaponName(1);
        v.info=edf::wing::Equipped()==edf::wing::LoadoutIds{} ?
               "Both starter weapons are available on every installation." :
               "Use the same EDF 4.1 weapon catalog on both PCs.";
      }
      break;
    case Page::kHost:
      v.category="ONLINE CO-OP";
      v.title="Host Game";
      rows[0]={Icon::kPlus,"Create Room",relay?"Both players connect out to the relay.":"Direct internet play needs UDP port 27717 open."};
      rows[1]={Icon::kCopy,"Paste Address","Paste a public IP, DNS name or relay ticket."};
      v.status=display;
      v.detail=relay?"Private relay":"Use the local address for LAN play.";
      v.info=relay?"A private relay ticket is ready.":"For direct internet play, forward UDP port 27717 to this PC.";
      break;
    case Page::kJoin:
      v.category="ONLINE CO-OP";
      v.title="Join Game";
      rows[0]={Icon::kCopy,"Paste Invite","Copy the complete invite link, then paste it here."};
      rows[1]={Icon::kGlobe,"Connect","Join the host's room with your own game and save."};
      v.status=f.invite.code.empty()?"Waiting for invite":display;
      break;
    case Page::kLobby: {
      v.category="ONLINE CO-OP";
      v.title=f.hosting?"Host Lobby":"Squad Lobby";
      std::string state=v.connected?"Connected":"Contacting server...";
      if(!v.connected) {
        const auto status=ClientSession::Global().View();
        if(status.state==ClientState::kFailed || status.state==ClientState::kDisconnected)
          state=status.status.empty()?"Disconnected":status.status;
      }
      if(relay) {
        const auto s=edf::GetLocalHostEngineBridge()->relay.state();
        if(s==RelayBridge::State::kUnreachable) state="Relay unavailable";
        if(s==RelayBridge::State::kWaiting) state="Waiting for relay partner";
      }
      const int n=int(!v.stats[0].empty())+int(!v.stats[4].empty());
      v.status=state+"    "+std::to_string(n)+" / 2";
      if(n==1) v.detail="Waiting for a teammate.";
      else if(!n) v.detail=display;
      rows[0]={Icon::kAim,"Deploy","Choose the same mission and difficulty on both PCs."};
      if(f.hosting) rows[1]={Icon::kCopy,"Copy Invite","Share the invite privately with your teammate."};
      else rows[1]={Icon::kLeave,"Leave Room","Disconnect and return to online co-op."};
      break;
    }
    case Page::kTools:
      v.category="SELECT MODE";
      v.title="Operations";
      v.art=f.index?Backdrop::kSkyline:Backdrop::kStreet;
      rows[0]={Icon::kMap,"Map Lab","Edit the battlefield or play a custom city mission."};
      rows[1]={Icon::kDisplay,"Graphics","Choose between original and remastered lighting."};
      break;
    case Page::kMap:
      v.category="OPERATIONS";
      v.title="Map Lab";
      v.count=3;
      v.art=Backdrop::kStreet;
      rows[0]={Icon::kMap,"Edit Mission","Open the 3D placement tools when the mission starts."};
      rows[1]={Icon::kAim,"City Ambush","Survive four extra attack waves in the city."};
      rows[2]={Icon::kAim,"Proving Ground","Press F3 in the mission to open the range controls."};
      v.status=f.index?"Mission 1    Arrival":"In-game editor";
      v.detail=f.index?"Select Arrival on the next mission screen.":"Deploy to a mission. Use F3 to toggle the editor.";
      if(f.index==1) v.info="Defend the city against two ant swarms, a spider attack and a final wave of UFOs.";
      if(f.index==2) v.info="Test vehicles and enemies in the city. In co-op, the host controls spawns and resets.";
      break;
    case Page::kClass:
      v.title="Select Class";
      v.count=3;
      v.art=f.index?Backdrop::kSkyline:Backdrop::kSquad;
      rows[0]={Icon::kTrooper,"Ranger","Choose your weapons at EDF Headquarters."};
      rows[1]={Icon::kWings,"Wing Diver","Hold Jump to take off. Release to save energy."};
      rows[2]={Icon::kWeapon,"Wing Diver Equipment","Choose two weapons for your Wing Diver."};
      if(GearLocked()) {
        v.disabled[0]=v.disabled[1]=v.disabled[2]=true;
        v.message="Choose your class and equipment before joining a squad.";
      } else if(edf::wing::Loading()) v.message="Reading Wing Diver weapons...";
      v.checked=v.wing?1:0;
      v.stats[0]=edf::wing::WeaponName(0);
      v.stats[1]=edf::wing::WeaponName(1);
      break;
    case Page::kWingSlots: case Page::kWingWeapons: case Page::kWingEquip:
      f.loadout.Label(v,f.index,GearLocked());
      break;
    case Page::kGraphics: {
      v.category="OPERATIONS";
      v.title="Graphics";
      v.art=Backdrop::kSkyline;
      v.count=6;
      rows[0]={Icon::kDisplay,"Original","Use EDF's original exposure and bloom."};
      rows[1]={Icon::kDisplay,"Remastered","Recover highlights and sharpen distant textures."};
      rows[2]={Icon::kDisplay,"Ray Tracing","Trace sunlight and contact shadows on the city."};
      rows[3]={Icon::kGear,"Native resolution","Use the full render size without temporal processing."};
      rows[4]={Icon::kGear,"NVIDIA DLAA","Smooth edges at native resolution."};
      rows[5]={Icon::kGear,"DLSS Quality","Reconstruct full resolution from a smaller scene."};
      v.disabled[2]=!edf::native::NativeRayLightingSupported();
      v.disabled[4]=v.disabled[5]=!edf::native::NativeDlssCompiled();
      v.checked=edf::native::NativeRayLightingOn()?2:rex::cvar::GetFlagByName("edf_remaster")=="true"?1:0;
      auto mode=rex::cvar::GetFlagByName("edf_dlss");
      auto fsr=rex::cvar::GetFlagByName("edf_native_fsr");
      v.checked_alt=mode=="dlaa"?4:mode=="quality"?5:fsr=="off" || fsr.empty()?3:-1;
      v.status=rows[v.checked].label;
      v.detail=v.checked_alt<0?std::string("FSR ")+fsr:rows[v.checked_alt].label;
      v.stats[0]=v.checked_alt<4?"":edf::native::NativeDlssRunning()?"Processing frames":"Applies in mission";
      if(v.disabled[f.index]) rows[f.index].hint=f.index==2?
        "Requires Direct3D 12 and a GPU with DXR 1.1.":"This build has no NVIDIA DLSS runtime.";
      break;
    }
    default:break;
  }
  return v;
}

void PublishMenu() { edf::front::PublishScreen(Labels()); }

void Switch(const GuestMemory& m, Page next, unsigned which = 0) {
  frontend.page = next;
  frontend.notice.clear();
  edf::front::accepting_invite = next == Page::kHost || next == Page::kJoin;
  edf::front::paste_requested = false;
  frontend.index = which;
  frontend.loadout.Refresh(next,frontend.index);
  m.W32(frontend.object + kSelection, 0);
  m.W32(frontend.object + kAnimation, 0);
  REXLOG_INFO("Native menu: {}", Labels().title);
}
void Prepare(const GuestMemory& m, bool host) {
  frontend.hosting = host;
  frontend.invite = {};
  if (host) frontend.invite.address.host = edf::front::LocalAddress();
  Switch(m, host ? Page::kHost : Page::kJoin);
}
void PasteAddress(const GuestMemory& m) {
  const auto parsed = edf::net::ParseInvite(edf::front::Paste(), frontend.hosting);
  if (!parsed) {
    frontend.notice = frontend.hosting ? "Paste an IPv4, DNS or relay ticket." : "Invalid link. Copy the full invite.";
    return;
  }
  frontend.invite = *parsed;
  frontend.notice = frontend.hosting ? "Address ready" : "Ready to connect";
  frontend.index = frontend.hosting ? 0 : 1;
}
void Connect(const GuestMemory& m) {
  if (frontend.hosting) frontend.invite.code = edf::net::NewRoomCode();
  if (frontend.invite.code.empty()) {
    frontend.notice = frontend.hosting ? "Room setup failed" : "Paste an invitation first";
    return;
  }
  std::string error;
  if (edf::net::EnterRoom(frontend.invite, frontend.hosting, error)) {
    Switch(m, Page::kLobby, frontend.hosting);
    return;
  }
  frontend.notice = error;
}
void Feedback(GuestCalls& g, bool cancel) {
  // Same short sound key, string object and audio dispatcher as PlayerNumSelect.
  const auto& m = g.memory();
  const uint32_t manager = m.U32(0x8257878c);
  if (!GuestMemory::Heap(manager)) return;
  const uint32_t text = g.Alloc(28);
  g.Call(sub_820A0E88, GuestCalls::R({text, cancel ? 0x82012b88u : 0x82012b94u}));
  g.Call(sub_82124CA8, GuestCalls::R({manager, text}));
  g.Call(sub_820A0858, GuestCalls::R({text}));
}
void Leave(const GuestMemory& m) {
  edf::net::LeaveRoom();
  frontend.invite = {};
  Switch(m, Page::kOnline, !frontend.hosting);
}

bool Accept(const GuestMemory& m, bool right) {
  switch (frontend.page) {
    case Page::kPlay:
      if (frontend.index >= 2) {
        frontend.via_tools = false;
        if(frontend.index==4) Switch(m,Page::kClass,edf::wing::Selected()?1:0);
        else Switch(m, frontend.index == 2 ? Page::kMap : Page::kGraphics);
        break;
      }
      if (!right) {
        m.W32(frontend.object + kSelection, 0);
        return false;
      }
      if (ClientSession::Global().connected()) Switch(m, Page::kLobby);
      else Switch(m, Page::kCoop);
      break;
    case Page::kCoop:
      if (right) {
        edf::front::retail::SetSplit(true);
        m.W32(frontend.object + kSelection, 1);
        return false;  // Let EDF assign the second local controller.
      }
      Switch(m, Page::kOnline);
      break;
    case Page::kOnline: Prepare(m, !right); break;
    case Page::kHost: case Page::kJoin:
      if (right == frontend.hosting) PasteAddress(m);
      else Connect(m);
      break;
    case Page::kLobby:
      if (right) {
        if (!frontend.hosting) Leave(m);
        else frontend.notice = edf::front::CopyInvite(frontend.invite.Text()) ?
            "Copied. Share the link privately." : "Clipboard busy. Try again.";
      } else if (ClientSession::Global().connected()) {
        m.W32(frontend.object + kSelection, 0);
        return false;
      } else frontend.notice = "Wait for connection or press B.";
      break;
    case Page::kTools: Switch(m, right ? Page::kGraphics : Page::kMap); break;
    case Page::kMap:
      edf::front::next_deployment = frontend.index==2 ? edf::front::Deployment::kSandbox :
          right ? edf::front::Deployment::kCityAmbush : edf::front::Deployment::kEdit;
      m.W32(frontend.object + kSelection, 0);
      return false;
    case Page::kClass:
      if(GearLocked()) break;
      if(frontend.index==2) Switch(m,Page::kWingSlots,frontend.loadout.slot);
      else {
        edf::wing::Select(frontend.index==1);
        frontend.notice=frontend.index?"Wing Diver selected.":"Ranger selected.";
      }
      break;
    case Page::kWingSlots: {
      auto& menu=frontend.loadout;
      menu.slot=frontend.index;
      Switch(m,Page::kWingWeapons,menu.Focus(edf::wing::DisplayedEquipment()[menu.slot]));
      break;
    }
    case Page::kWingWeapons: {
      auto& menu=frontend.loadout;
      if(auto* weapon=menu.At(frontend.index)) {
        menu.candidate=weapon->id;
        Switch(m,Page::kWingEquip);
      }
      break;
    }
    case Page::kWingEquip: {
      auto& menu=frontend.loadout;
      if(right) Switch(m,Page::kWingWeapons,menu.Focus(menu.candidate));
      else if(!GearLocked()) {
        if(menu.Find(menu.candidate) && edf::wing::Equip(menu.slot,menu.candidate)) {
          Switch(m,Page::kWingSlots,menu.slot);
          frontend.notice=edf::wing::WeaponName(menu.slot)+" equipped.";
        } else frontend.notice="This weapon is unavailable.";
      }
      break;
    }
    case Page::kGraphics:
      if(frontend.index==2 && !edf::native::NativeRayLightingSupported()) {
        frontend.notice="Ray tracing is unavailable.";
        break;
      }
      if(frontend.index>=4 && !edf::native::NativeDlssCompiled()) {
        frontend.notice="DLSS is unavailable.";
        break;
      }
      if(frontend.index<3) {
        rex::cvar::SetFlagByName("edf_remaster", frontend.index ? "true" : "false");
        edf::native::SetNativeRayLighting(frontend.index==2);
      } else {
        rex::cvar::SetFlagByName("edf_native_fsr","off");
        rex::cvar::SetFlagByName("edf_dlss",frontend.index==5?"quality":frontend.index==4?"dlaa":"off");
      }
      frontend.notice=frontend.index>=4?"DLSS requires a supported NVIDIA GPU.":"Settings applied.";
      break;
    default:break;
  }
  return true;
}
void Back(const GuestMemory& m) {
  switch (frontend.page) {
    case Page::kOnline: Switch(m, Page::kCoop); break;
    case Page::kHost: case Page::kJoin: Switch(m, Page::kOnline, !frontend.hosting); break;
    case Page::kLobby: Leave(m); break;
    case Page::kClass: Switch(m,Page::kPlay,4); break;
    case Page::kWingSlots: Switch(m,Page::kClass,2); break;
    case Page::kWingWeapons: Switch(m,Page::kWingSlots,frontend.loadout.slot); break;
    case Page::kWingEquip:
      Switch(m,Page::kWingWeapons,frontend.loadout.Focus(frontend.loadout.candidate));
      break;
    case Page::kMap: case Page::kGraphics:
      Switch(m, frontend.via_tools ? Page::kTools : Page::kPlay,
             (frontend.via_tools ? 0u : 2u) + unsigned(frontend.page == Page::kGraphics));
      break;
    default: Switch(m, Page::kPlay, frontend.page == Page::kCoop); break;
  }
}
}  // namespace

REX_HOOK_RAW(sub_82184800) {
  const uint32_t window = ctx.r3.u32;
  __imp__sub_82184800(ctx, base);
  const bool online = ClientSession::Global().connected();
  if (!online) frontend = {};
  frontend.object = window;
  edf::front::retail::SetSplit(false);
  frontend.page = Page::kPlay;
  frontend.index = 0;
  frontend.notice.clear();
  frontend.via_tools = false;
  frontend.held = edf::net::PublishedLocalInput().buttons;
  edf::front::accepting_invite = false;
  edf::front::next_deployment = edf::front::Deployment::kNormal;
  static bool startup = true;
  if (startup && !online) {
    startup = false;
    const char* page = std::getenv("EDF_COOP_PAGE");
    if (page && GuestMemory::Heap(window, 356)) {
      const GuestMemory m(base);
      const std::string_view requested(page);
      if (requested == "host" || requested == "join") Prepare(m, requested == "host");
      if (requested == "online") Switch(m, Page::kOnline);
      if (requested == "map") Switch(m, Page::kMap);
      if (requested == "class") Switch(m, Page::kClass,edf::wing::Selected()?1:0);
      if (requested == "graphics") Switch(m, Page::kGraphics);
    }
  }
  PublishMenu();
  REXLOG_INFO("Native menu: PlayerNumSelect initialized window={:#x}", window);
}

REX_HOOK_RAW(sub_82184278) {
  const uint32_t window = ctx.r3.u32;
  if (!edf::front::installed || !GuestMemory::Heap(window,356)) {
    __imp__sub_82184278(ctx,base);
    return;
  }
  const GuestMemory m(base);
  // Keep the same surface visible through the stock open/close animation.
  // When a second pad is requested let the native assignment dialog show.
  if(!m.U32(window+348)) edf::front::retail::FrontendVisible();
}

// Only inject a mouse confirmation while EDF is processing this specific
// window. Input for all other windows, including the second pad, stays native.
static void ObserveInput(uint8_t* base,uint32_t out,uint32_t window) {
  if (mouse_confirm && mouse_confirm==window && out) GuestMemory(base).W8(out,1);
  else if (mouse_cancel && mouse_cancel==window && out) GuestMemory(base).W8(out+1,1);
  else edf::front::retail::Input(base,out,window);
}

REX_HOOK_RAW(sub_820C1F08) {
  const auto out=ctx.r3.u32,window=ctx.r4.u32;
  __imp__sub_820C1F08(ctx,base);
  ObserveInput(base,out,window);
}

#define EDF_FAST_PROC extern "C" __attribute__((regcall)) void
EDF_FAST_PROC edf_retail_820C1D28(PPCContext&,uint8_t*,uint64_t,uint64_t);
EDF_FAST_PROC __fast_sub_820C1D28(PPCContext& ctx,uint8_t* base,uint64_t window,uint64_t slot) {
  edf::front::retail::Bind(base,uint32_t(window));
  edf_retail_820C1D28(ctx,base,window,slot);
}
EDF_FAST_PROC edf_retail_821ADCE8(PPCContext&,uint8_t*,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,
                                   double,double,double,double,double,double);
EDF_FAST_PROC __fast_sub_821ADCE8(PPCContext& ctx,uint8_t* base,uint64_t stack,uint64_t font,uint64_t color,
                                  uint64_t address,uint64_t flags,double x,double y,double z,double a,double b,double c) {
  ObserveText(base,uint32_t(address),uint32_t(color),x,y);
  edf_retail_821ADCE8(ctx,base,stack,font,color,address,flags,x,y,z,a,b,c);
}
EDF_FAST_PROC edf_retail_820C1F08(PPCContext&,uint8_t*,uint64_t,uint64_t,uint64_t,uint64_t);
EDF_FAST_PROC __fast_sub_820C1F08(PPCContext& ctx,uint8_t* base,uint64_t stack,uint64_t out,uint64_t window,uint64_t pad) {
  edf_retail_820C1F08(ctx,base,stack,out,window,pad);
  ObserveInput(base,uint32_t(out),uint32_t(window));
}
EDF_FAST_PROC edf_retail_820C1D40(PPCContext&,uint8_t*,uint64_t,uint64_t,uint64_t);
EDF_FAST_PROC __fast_sub_820C1D40(PPCContext& ctx,uint8_t* base,uint64_t stack,uint64_t out,uint64_t window) {
  edf_retail_820C1D40(ctx,base,stack,out,window);
  ObserveInput(base,uint32_t(out),uint32_t(window));
}
#undef EDF_FAST_PROC
REX_HOOK_RAW(sub_821845B8) {
  const uint32_t window=ctx.r3.u32;
  if (!edf::front::installed || !GuestMemory::Heap(window,356)) {
    __imp__sub_821845B8(ctx,base);
    return;
  }
  GuestCalls g(ctx,base);
  const auto& m=g.memory();
  if (frontend.object!=window) frontend={Page::kPlay,0,window};
  const uint32_t evt=g.Alloc(8);
  g.Call(sub_820C1F08,GuestCalls::R({evt,window,0}));
  const bool accept=m.U8(evt);
  bool back=m.U8(evt+1);
  const auto buttons=edf::net::PublishedLocalInput().buttons;
  const uint16_t pressed=buttons & ~frontend.held;
  frontend.held=buttons;
  bool consume=false,click=false,cancel=false,extra=false;
  const auto pointer=edf::front::menu_pointer.exchange(-1);
  if (m.U32(window+100)==3 && !m.U8(window+110) && !m.U32(window+348)) {
    auto& menu=frontend.loadout;
    menu.Refresh(frontend.page,frontend.index);
    const unsigned total=RowCount();
    const bool browsing=frontend.page==Page::kWingWeapons;
    bool left=m.U8(evt+7),right=m.U8(evt+6),up=m.U8(evt+4),down=m.U8(evt+5);
    if (pointer>=0 && ((pointer>>16)&255)==int(frontend.page) &&
        (!browsing || unsigned(pointer>>24)==menu.group) && unsigned(pointer&4095)<total &&
        !m.U32(evt) && !m.U32(evt+4)) {
      const auto action=Action((pointer>>12)&15);
      if(action==Action::Focus || action==Action::Accept) frontend.index=unsigned(pointer&4095);
      click=action==Action::Accept;
      cancel=action==Action::Cancel;
      extra=action==Action::Extra;
      left=action==Action::Left;
      right=action==Action::Right;
      up=action==Action::Up;
      down=action==Action::Down;
      back=cancel;
    }
    // PlayerNumSelect supplies the repeat delay for both sticks and D-pad.
    // Natively the window has room for only two indices. Keep its array
    // index bounded and translate to the original value only on acceptance.
    if(browsing && (left || right)) frontend.index=menu.Turn(right);
    else if (up || left) frontend.index=frontend.index?frontend.index-1:total-1;
    else if (down || right) frontend.index=(frontend.index+1)%total;
    if(up || down || left || right) frontend.notice.clear();
    if (frontend.page==Page::kPlay && (extra || (pressed&0x8000))) {
      frontend.via_tools=true;
      Switch(m,Page::kTools);
      consume=true;
    } else if (edf::front::accepting_invite && (edf::front::paste_requested.exchange(false) || extra || (pressed&0x4000))) {
      PasteAddress(m);
      consume=true;
    } else if (back && frontend.page!=Page::kPlay) {
      Back(m);
      consume=true;
    } else if ((accept || click) && !back) {
      consume=Accept(m,frontend.index!=0);
    }
  }
  if (consume && (accept || click || back)) Feedback(g,back);
  if (!consume && (accept || click || back)) {
    edf::front::accepting_invite=false;
    if (frontend.page!=Page::kCoop || back) edf::front::retail::SetSplit(false);
  }
  PublishMenu();
  if (consume) m.W8(window+110,1);
  if (click && !consume) mouse_confirm=window;
  if (cancel && !consume) mouse_cancel=window;
  __imp__sub_821845B8(ctx,base);
  mouse_confirm=mouse_cancel=0;
  if (consume) m.W8(window+110,0);
}
#endif
