#pragma once

#include <filesystem>
#include <thread>

namespace edf {
// Prime the filesystem cache without changing the engine's handles, completion
// semantics, asset paths, or the files themselves. Stop with the application.
std::jthread PrimeStreamCache(const std::filesystem::path& root);
}  // namespace edf
