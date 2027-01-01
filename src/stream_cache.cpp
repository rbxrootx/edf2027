#include "stream_cache.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <chrono>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

REXCVAR_DEFINE_BOOL(edf_stream_cache, true, "EDF2027",
    "Read streaming sound banks and combat assets into the OS cache in the background when RAM allows (restart)");

namespace edf {
#ifdef _WIN32
namespace {
namespace fs = std::filesystem;
constexpr uint64_t kMiB = 1024u * 1024u;
constexpr uint64_t kReserve = 2048 * kMiB;
constexpr uint64_t kMaxRead = 1024 * kMiB;

uint64_t Available() {
  MEMORYSTATUSEX status{};
  status.dwLength = sizeof(status);
  return GlobalMemoryStatusEx(&status) ? status.ullAvailPhys : 0;
}

class Warmer {
 public:
  explicit Warmer(std::stop_token stop) : stop_(stop) {}

  void Run(const fs::path& root) {
    // Give the foreground its first reads. Stop promptly on a quick exit.
    for (int i = 0; i < 20 && !stop_.stop_requested(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    auto ram = Available();
    if (ram <= kReserve + 320 * kMiB || stop_.stop_requested()) return;
    remaining_ = std::min(kMaxRead, ram - kReserve);
    auto start = std::chrono::steady_clock::now();
    // Voice seeks jump between unrelated 64 KiB chunks on the simulation
    // thread. The other banks stream larger chunks in the same call path.
    const auto sound = root / "Sound";
    Read(sound / "tikyuuX_Voice.xwb");
    Read(sound / "tikyuuX_SEstream.xwb");
    Read(sound / "tikyuuX_SE.xwb");
    // Actors may be requested for the first time mid-wave.
    for (const auto* dir : {"Object", "Shader", "Weapon"}) {
      std::error_code ec;
      for (fs::directory_iterator it(root / dir, ec), end; !ec && it != end && remaining_;
           it.increment(ec)) {
        if (stop_.stop_requested()) return;
        const auto& file = it->path();
        const auto ext = file.extension();
        if (ext == ".Dxb" || ext == ".Dxm" || ext == ".Sgo" || ext == ".dxsl" || ext == ".fx")
          Read(file);
      }
    }
    Read(sound / "tikyuuX_Music.xwb");
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    REXLOG_INFO("Background stream cache: {} files, {} MiB in {:.2f} s", files_, bytes_ / kMiB, seconds);
  }

 private:
  void Read(const fs::path& path) {
    if (stop_.stop_requested() || !remaining_) return;
    // No SEQUENTIAL_SCAN, which encourages Windows to discard earlier pages
    // on the next read. Retention and eviction remain under normal OS control.
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (GetFileType(handle) == FILE_TYPE_DISK && GetFileSizeEx(handle, &size) &&
        size.QuadPart > 0 && uint64_t(size.QuadPart) <= remaining_) {
      uint64_t left = uint64_t(size.QuadPart);
      while (left && !stop_.stop_requested()) {
        if ((bytes_ / kMiB) % 32 == 0 && Available() < kReserve) {
          remaining_ = 0;
          break;
        }
        const DWORD count = DWORD(std::min(left, kMiB));
        DWORD done = 0;
        if (!ReadFile(handle, buffer_.get(), count, &done, nullptr) || !done) break;
        left -= done;
        remaining_ -= done;
        bytes_ += done;
      }
      if (!left) ++files_;
    }
    CloseHandle(handle);
  }

  std::stop_token stop_;
  uint64_t remaining_ = 0, bytes_ = 0;
  unsigned files_ = 0;
  std::unique_ptr<char[]> buffer_ = std::make_unique_for_overwrite<char[]>(kMiB);
};
}  // namespace
#endif

std::jthread PrimeStreamCache(const std::filesystem::path& root) {
#ifdef _WIN32
  if (REXCVAR_GET(edf_stream_cache) && !root.empty()) {
    try {
      return std::jthread([root](std::stop_token stop) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        try {
          Warmer(stop).Run(root);
        } catch (const std::exception& ex) {
          REXLOG_WARN("Background stream cache stopped: {}", ex.what());
        }
      });
    } catch (const std::exception& ex) {
      REXLOG_WARN("Background stream cache unavailable: {}", ex.what());
    }
  }
#endif
  return {};
}
}  // namespace edf
