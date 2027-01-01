#pragma once

// A scripted co-op menu test must never use the person's desktop clipboard.
// Its harness owns a short-lived local mapping and seeds the host address.
// All failures in this path stay private, including a missing mapping.
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#endif

namespace edf::net::test_clipboard {
inline bool Active() {
  const char* mode = std::getenv("EDF_AUTOMATED_TEST");
  return mode && std::string_view(mode) == "1";
}

inline bool Exchange(std::string& value, bool write) {
#ifdef _WIN32
  const char* channel = std::getenv("EDF_TEST_INVITE_CHANNEL");
  if (!Active() || !channel || value.size() > 400) return false;
  const std::string_view tag(channel);
  if (tag.size() != 32 || tag.find_first_not_of("0123456789abcdef") != std::string_view::npos)
    return false;
  const std::string name = std::string("Local\\EDFCoopTest_") + channel;
  constexpr auto access = FILE_MAP_READ | FILE_MAP_WRITE;
  const auto handle = OpenFileMappingA(access, FALSE, name.c_str());
  if (!handle) return false;
  auto* view = static_cast<char*>(MapViewOfFile(handle, access, 0, 0, 512));
  CloseHandle(handle);
  if (!view) return false;
  auto* guard = reinterpret_cast<volatile LONG*>(view);
  bool ok = false;
  if (InterlockedCompareExchange(guard, 1, 0) == 0) {
    char* data = view + sizeof(LONG);
    if (write) {
      std::memset(data, 0, 401);
      std::memcpy(data, value.data(), value.size());
      ok = true;
    } else if (auto* end = static_cast<char*>(std::memchr(data, 0, 401))) {
      value.assign(data, end);
      ok = true;
    }
    InterlockedExchange(guard, 0);
  }
  UnmapViewOfFile(view);
  return ok;
#else
  (void)value;
  (void)write;
  return false;
#endif
}
inline std::string Paste() {
  std::string text;
  text.reserve(400);
  if (Exchange(text, false)) return text;
  return {};
}
inline bool Copy(std::string text) { return Exchange(text, true); }
}  // namespace edf::net::test_clipboard
