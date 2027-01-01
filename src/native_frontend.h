#pragma once
#include <atomic>

namespace edf::front {
enum class Deployment { kNormal, kEdit, kCityAmbush, kSandbox };
inline std::atomic<Deployment> next_deployment{Deployment::kNormal};
inline std::atomic<bool> paste_requested{false};
inline std::atomic<bool> accepting_invite{false};
}  // namespace edf::front
