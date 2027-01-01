#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>
#endif
#include "multiplayer/test_clipboard.h"
#include <algorithm>
#include <string>
#include <vector>
#include <optional>

namespace edf::front {
#ifdef _WIN32
inline HWND GameWindow() {
  HWND window = nullptr;
  EnumWindows([](HWND handle, LPARAM result) -> BOOL {
    DWORD owner = 0;
    GetWindowThreadProcessId(handle, &owner);
    if (owner != GetCurrentProcessId() || GetWindow(handle, GW_OWNER) || !IsWindowVisible(handle)) return TRUE;
    *reinterpret_cast<HWND*>(result) = handle;
    return FALSE;
  }, reinterpret_cast<LPARAM>(&window));
  return window;
}
#endif

// Read only after a Paste action. Never log clipboard contents.
inline std::string Paste() {
  if (edf::net::test_clipboard::Active()) return edf::net::test_clipboard::Paste();
#ifdef _WIN32
  std::string text;
  if (!OpenClipboard(GameWindow())) return {};
  if (auto data = GetClipboardData(CF_UNICODETEXT)) {
    if (auto chars = static_cast<const wchar_t*>(GlobalLock(data))) {
      const size_t count = std::min<size_t>(401, GlobalSize(data) / sizeof(wchar_t));
      for (size_t i = 0; i != count && chars[i]; ++i) {
        if (chars[i] > 127) { text.clear(); break; }
        text.push_back(static_cast<char>(chars[i]));
      }
      GlobalUnlock(data);
    }
  }
  CloseClipboard();
  return text;
#else
  return {};
#endif
}

inline bool CopyInvite(const std::string& text) {
  if (edf::net::test_clipboard::Active()) return edf::net::test_clipboard::Copy(text);
#ifdef _WIN32
  const auto size = (text.size() + 1) * sizeof(wchar_t);
  auto data = GlobalAlloc(GMEM_MOVEABLE, size);
  if (!data) return false;
  auto chars = static_cast<wchar_t*>(GlobalLock(data));
  if (!chars) { GlobalFree(data); return false; }
  for (size_t i = 0; i <= text.size(); ++i) chars[i] = wchar_t(text[i]);
  GlobalUnlock(data);
  bool ok = false;
  if (OpenClipboard(GameWindow())) {
    ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
    CloseClipboard();
  }
  if (!ok) GlobalFree(data);
  return ok;
#else
  return false;
#endif
}

inline std::string LocalAddress() {
#ifdef _WIN32
  ULONG size = 15000;
  std::vector<uint64_t> bytes((size + 7) / 8);
  const auto flags = GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_DNS_SERVER |
                     GAA_FLAG_INCLUDE_GATEWAYS;
  for (int i = 0; i < 2; ++i) {
    auto list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(bytes.data());
    auto rc = GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size);
    if (rc == ERROR_BUFFER_OVERFLOW) { bytes.resize((size + 7) / 8); continue; }
    if (rc != NO_ERROR) break;
    for (auto a = list; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
          a->IfType == IF_TYPE_TUNNEL || !a->FirstGatewayAddress) continue;
      for (auto u = a->FirstUnicastAddress; u; u = u->Next) {
        auto address = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
        if (!address || address->sin_family != AF_INET) continue;
        char host[INET_ADDRSTRLEN]{};
        if (InetNtopA(AF_INET, &address->sin_addr, host, sizeof(host))) return host;
      }
    }
    break;
  }
#endif
  return "127.0.0.1";
}
}  // namespace edf::front
