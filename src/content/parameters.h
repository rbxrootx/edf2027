#pragma once
#include "local_catalog.h"
#include <bit>
#include <cmath>
#include <functional>

namespace edf::content {
// Non-owning views into user-provided SGO records. An invalid child
// cannot point outside the input even if its 32-bit relative offset wraps.
class Field {
 public:
  Field()=default;
  Field(Bytes b,size_t offset,bool big);
  bool valid() const { return !bytes_.empty(); }
  uint32_t type() const { return type_; }
  uint32_t size() const { return count_; }
  Field Child(size_t i) const;
  std::optional<float> Number() const;
  Bytes Blob() const;
  std::string Text(size_t limit=256) const;
 private:
  Bytes bytes_;
  size_t p_=0;
  bool big_=false;
  uint32_t type_=~0u,count_=0,data_=0;
};
class Parameters {
 public:
  explicit Parameters(Bytes bytes);
  size_t size() const { return count_; }
  size_t names() const { return names_; }
  std::string Name(size_t i) const;
  uint32_t Index(size_t i) const;
  Field Value(size_t i) const;
  Field Get(std::string_view name) const;
 private:
  Bytes bytes_;
  bool big_=false;
  size_t count_=0,values_=0,names_=0,labels_=0;
};
} // namespace edf::content
