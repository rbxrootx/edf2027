#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace edf::content {
using Bytes=std::span<const uint8_t>;
enum class Encoding : uint8_t { Raw, Cmpl, CriLayla };
enum class Kind : uint8_t {
  Unknown, Model, Texture, Animation, Motion, Parameters, Map, Placement, Sound, Effect, Count
};
struct Record {
  std::string name;
  uint64_t offset=0;
  uint32_t stored=0, bytes=0, source=0;
  Kind kind=Kind::Unknown;
  Encoding encoding=Encoding::Raw;
  // An SSA archive identifies a resource set, not its position in the
  // catalog. Textures with the same name in other sets are independent.
  uint64_t group=0;
};
struct Source {
  std::filesystem::path path;
  uint64_t size=0;
  std::filesystem::file_time_type modified;
};
struct Catalog {
  std::vector<Source> sources;
  std::vector<Record> records;
  size_t archives=0;
  // Read-only. Does not load any code, execute scripts or unpack a game
  // directory. Access stays limited to the selected files.
  void Mount(const std::filesystem::path& path);
  void Index(Bytes bytes, uint32_t source);
  std::vector<uint8_t> Read(const Record& record,size_t limit=64u<<20) const;
  const Record* Find(std::string_view name) const;
};
std::vector<uint8_t> Decode(Encoding encoding,Bytes bytes,size_t limit);
std::string_view KindName(Kind kind);
std::string Utf16(Bytes bytes,size_t offset,bool big,size_t max_chars=255);
uint32_t Word(Bytes bytes,size_t offset,bool big=false);
} // namespace edf::content
