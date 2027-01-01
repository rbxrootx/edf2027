#include "local_catalog.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace edf::content {
namespace {
bool Prefix(Bytes b,std::string_view marker) {
  return b.size()>=marker.size() && !std::memcmp(b.data(),marker.data(),marker.size());
}
std::string Lower(std::string_view name) {
  std::string text(name);
  for(auto& c:text) if(c>='A' && c<='Z') c+='a'-'A';
  return text;
}
Kind Classify(Bytes b,std::string_view name={}) {
  using namespace std::literals;
  const auto s=Lower(name);
  if(Prefix(b,"MDB0") || s.ends_with(".mdb")) return Kind::Model;
  if(Prefix(b,"DDS ") || s.ends_with(".dds")) return Kind::Texture;
  if(Prefix(b,"CANM") || s.ends_with(".canm")) return Kind::Animation;
  if(Prefix(b,"CAS\0"sv) || s.ends_with(".cas")) return Kind::Motion;
  if(Prefix(b,"SGO\0"sv) || Prefix(b,"\0OGS"sv) || s.ends_with(".sgo")) return Kind::Parameters;
  if(Prefix(b,"MARC") || s.ends_with(".map") || s.ends_with(".mrab")) return Kind::Map;
  if(Prefix(b,"RMPA") || Prefix(b,"\0PMR"sv) || s.ends_with(".rmpa")) return Kind::Placement;
  if(Prefix(b,"RIFF") || s.ends_with(".wav")) return Kind::Sound;
  if(s.ends_with(".eff") || s.ends_with(".efarc")) return Kind::Effect;
  return Kind::Unknown;
}
constexpr uint32_t kMaxRecords=300000;
constexpr size_t kMaxFile=16ull<<30;
void Add(Catalog& cat,Record r) {
  if(cat.records.size()>=kMaxRecords) throw std::runtime_error("content index limit exceeded");
  cat.records.push_back(std::move(r));
}
// Scan only self-contained, documented data records. All SSA member
// offsets are relative to their archive, and names to their table row.
size_t Archive(Catalog& cat,Bytes b,uint64_t base,uint32_t source) {
  if(b.size()<40 || Word(b,4)!=0x110) return 0;
  const size_t header=Word(b,8),count=Word(b,20),table=Word(b,24);
  if(header<40 || header>b.size() || count==0 || count>32768 ||
     table<40 || table+count*32>header || header>(32u<<20)) return 0;
  const auto saved=cat.records.size();
  size_t length=header;
  try {
    for(size_t i=0;i<count;++i) {
      const auto p=table+32*i;
      auto name=Utf16(b.first(header),p+Word(b,p),false);
      const size_t offset=Word(b,p+24),size=Word(b,p+4);
      if(offset<header || offset>b.size() || size>b.size()-offset || name.empty())
        throw std::runtime_error("invalid archive member");
      length=std::max(length,offset+size);
      const auto bytes=b.subspan(offset,size);
      const bool packed=Prefix(bytes,"CMPL");
      const auto n=packed?Word(bytes,4,true):uint32_t(size);
      const auto type=Classify(packed?Bytes{}:bytes,name);
      if(type!=Kind::Unknown) Add(cat,{std::move(name),base+offset,uint32_t(size),n,source,type,
                                     packed?Encoding::Cmpl:Encoding::Raw,base});
    }
  } catch(const std::runtime_error&) { cat.records.resize(saved); return 0; }
  ++cat.archives;
  return length;
}
size_t Compressed(Catalog& cat,Bytes b,uint64_t base,uint32_t source) {
  if(b.size()<272) return 0;
  const size_t size=272ull+Word(b,12),n=256ull+Word(b,8);
  if(size>b.size() || size>UINT32_MAX || n>UINT32_MAX || n-256>(size-272)*256) return 0;
  const auto kind=Classify(b.subspan(size-256,256));
  if(kind!=Kind::Unknown) Add(cat,{std::string(KindName(kind))+"@"+std::to_string(base),base,
    uint32_t(size),uint32_t(n),source,kind,Encoding::CriLayla,base});
  return size;
}

#ifdef _WIN32
struct Mapping {
  HANDLE file=INVALID_HANDLE_VALUE,map=nullptr;
  const uint8_t* data=nullptr;
  ~Mapping() {
    if(data) UnmapViewOfFile(data);
    if(map) CloseHandle(map);
    if(file!=INVALID_HANDLE_VALUE) CloseHandle(file);
  }
};
#endif
}

std::string_view KindName(Kind k) {
  static constexpr std::string_view labels[]={"other","model","texture","animation","motion","parameters",
      "map","placement","sound","effect"};
  static_assert(std::size(labels)==size_t(Kind::Count));
  return size_t(k)<std::size(labels)?labels[size_t(k)]:labels[0];
}
void Catalog::Index(Bytes b,uint32_t source) {
  // One sequential scan. Skip verified member ranges, including their
  // compressed payloads. Test signatures only after checking the length.
  for(size_t p=0;p+8<=b.size();) {
    size_t step=0;
    if(b[p]=='S' && !std::memcmp(b.data()+p,"SSA\0",4)) step=Archive(*this,b.subspan(p),p,source);
    else if(b[p]=='C' && !std::memcmp(b.data()+p,"CRILAYLA",8)) step=Compressed(*this,b.subspan(p),p,source);
    p+=step?step:1;
  }
}
void Catalog::Mount(const std::filesystem::path& path) {
  if(!std::filesystem::is_regular_file(path)) throw std::runtime_error("expected a local content file");
  const auto n=std::filesystem::file_size(path);
  if(n<8 || n>kMaxFile || sources.size()>=4096) throw std::runtime_error("invalid source size or too many sources");
  const auto source=uint32_t(sources.size());
  const auto timestamp=std::filesystem::last_write_time(path);
#ifdef _WIN32
  Mapping view;
  view.file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(view.file==INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open source read-only");
  view.map=CreateFileMappingW(view.file,nullptr,PAGE_READONLY,0,0,nullptr);
  if(!view.map) throw std::runtime_error("cannot map source");
  view.data=static_cast<const uint8_t*>(MapViewOfFile(view.map,FILE_MAP_READ,0,0,n));
  if(!view.data) throw std::runtime_error("cannot read source");
  const Bytes b(view.data,size_t(n));
#else
  if(n>(256ull<<20)) throw std::runtime_error("source too large for the portable test reader");
  std::vector<uint8_t> buffer(n);
  std::ifstream file(path,std::ios::binary);
  if(!file.read(reinterpret_cast<char*>(buffer.data()),n)) throw std::runtime_error("cannot read source");
  const Bytes b(buffer);
#endif
  const auto start=records.size(),previous=archives;
  try {
    if(Prefix(b,"CPK ") || Prefix(b,"CRILAYLA") || !std::memcmp(b.data(),"SSA\0",4)) {
      Index(b,source);
    } else {
      const auto name=path.filename().string();
      const auto type=Classify(b,name);
      if(type==Kind::Unknown || n>UINT32_MAX) throw std::runtime_error("unknown content type");
      Add(*this,{name,0,uint32_t(n),uint32_t(n),source,type,Encoding::Raw,0});
    }
    if(records.size()==start) throw std::runtime_error("no recognized asset records");
    sources.push_back({std::filesystem::absolute(path),n,timestamp});
  } catch(...) { records.resize(start); archives=previous; throw; }
}
std::vector<uint8_t> Catalog::Read(const Record& r,size_t limit) const {
  const auto& s=sources.at(r.source);
  if(r.offset>s.size || r.stored>s.size-r.offset || r.bytes>limit || r.stored>limit+limit/2+512)
    throw std::runtime_error("invalid content record size");
  if(std::filesystem::last_write_time(s.path)!=s.modified || std::filesystem::file_size(s.path)!=s.size)
    throw std::runtime_error("content changed, rebuild the index");
  std::ifstream f(s.path,std::ios::binary);
  std::vector<uint8_t> raw(r.stored);
  if(!f.seekg(std::streamoff(r.offset)) || !f.read(reinterpret_cast<char*>(raw.data()),r.stored))
    throw std::runtime_error("incomplete source record");
  if(r.encoding==Encoding::Raw) return raw;
  auto bytes=Decode(r.encoding,raw,limit);
  if(bytes.size()!=r.bytes) throw std::runtime_error("unexpected decoded size");
  return bytes;
}
const Record* Catalog::Find(std::string_view name) const {
  const auto query=Lower(name);
  for(const auto& entry:records) if(Lower(entry.name)==query) return &entry;
  return nullptr;
}
} // namespace edf::content
