#pragma once
#include "native_graphics/native_dds_decode.h"
#include "native_graphics/effect.h"
#include <string_view>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace edf::front {
struct Image {
  uint32_t w = 0, h = 0;
  std::vector<uint8_t> rgba;
};

// XUIZ v1 stores a big-endian table with a length-prefixed UTF-16 name
// per entry. Offsets are relative to the end of the table. Read only the
// selected member, and never extract a supplied archive path to disk.
class XuiArt {
 public:
  explicit XuiArt(const std::filesystem::path& file) : file_(file,std::ios::binary) {
    uint8_t header[22];
    if (!Read(header) || Big(header)!=0x5855495a || Big(header+4)!=1) return;
    auto size=Big(header+16);
    if (size>4*1024*1024) return;
    std::vector<uint8_t> table(size);
    if (!Read(table)) return;
    size_t at=0;
    for (unsigned i=0;i<unsigned(header[20])*256+header[21];++i) {
      if (table.size()-at<9) break;
      const auto* p=table.data()+at;
      const size_t count=p[8];
      if (count*2>table.size()-at-9) break;
      std::string name;
      for (size_t j=0;j<count;++j) name += p[9+j*2] ? '?' : char(p[10+j*2]);
      at+=9+count*2;
      members_.push_back({std::move(name),sizeof(header)+uint64_t(size)+Big(p+4),Big(p)});
    }
  }

  Image Get(const std::string& name) {
    for (const auto& member:members_) {
      if (member.name!=name || member.size>8*1024*1024 || member.size<128) continue;
      file_.clear();
      file_.seekg(member.offset);
      std::vector<uint8_t> bytes(member.size);
      if (!Read(bytes)) return {};
      return Decode(bytes);
    }
    return {};
  }

  static Image Decode(std::span<const uint8_t> bytes) {
    if(bytes.size()<128) return {};
    const auto word=[](const uint8_t* p) {
      return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
    };
    // This is a small UI resource. Bound allocation before invoking the
    // normal DDS validator, including on modified installations.
    if(word(bytes.data()+12)>2048 || word(bytes.data()+16)>2048) return {};
    auto dds=native::DecodeNativeDdsTexture(bytes);
    if(dds.cube || dds.levels.empty() || (dds.format!=28 && dds.format!=77)) return {};
    const auto& level=dds.levels.front();
    Image image{dds.width,dds.height,std::vector<uint8_t>(size_t(dds.width)*dds.height*4)};
    if(dds.format==28) {
      for(size_t y=0;y<image.h;++y)
        std::copy_n(level.bytes.data()+y*level.pitch,image.w*4,image.rgba.data()+y*image.w*4);
      return image;
    }
    // XUI's BC3 images, expanded for the native UI drawer's RGBA8 atlas contract.
    auto colour=[](const uint8_t* p) {
      unsigned v=unsigned(p[0]) | unsigned(p[1])<<8;
      return std::array<unsigned,3>{(v>>11)*255/31,((v>>5)&63)*255/63,(v&31)*255/31};
    };
    for(unsigned y=0;y<image.h;y+=4) for(unsigned x=0;x<image.w;x+=4) {
      const uint8_t* p=level.bytes.data()+size_t(y/4)*level.pitch+(x/4)*16;
      uint64_t alphas=0;
      for(int i=7;i>=2;--i) alphas=(alphas<<8)|p[i];
      const auto a=colour(p+8), b=colour(p+10);
      uint32_t rgb=word(p+12);
      for(unsigned i=0;i<16;++i,alphas>>=3,rgb>>=2) {
        const auto u=x+i%4,v=y+i/4;
        if(u>=image.w || v>=image.h) continue;
        auto* dest=image.rgba.data()+4*(size_t(v)*image.w+u);
        for(int j=0;j<3;++j) {
          const auto c=rgb&3;
          dest[j]=uint8_t(c==0?a[j]:c==1?b[j]:c==2?(a[j]*2+b[j])/3:(a[j]+b[j]*2)/3);
        }
        const auto c=unsigned(alphas&7);
        const unsigned m=p[0]>p[1]?7:5;
        dest[3]=uint8_t(c<2?p[c]:c>m?(c==7?255:0):((m+1-c)*p[0]+(c-1)*p[1])/m);
      }
    }
    return image;
  }

 private:
  static uint32_t Big(const uint8_t* p) {
    return uint32_t(p[0])<<24 | uint32_t(p[1])<<16 | uint32_t(p[2])<<8 | p[3];
  }
  bool Read(std::span<uint8_t> dest) {
    return bool(file_.read(reinterpret_cast<char*>(dest.data()),dest.size()));
  }
  struct Entry { std::string name; uint64_t offset; uint32_t size; };
  std::ifstream file_;
  std::vector<Entry> members_;
};
// Read the already installed UI atlas by DXB member name. Directory fields
// are relative to their own record, strings are UTF-16LE. Never dereference
// a guest pointer from the render thread.
class SystemArt {
 public:
  explicit SystemArt(const std::filesystem::path& path) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    if(!f || f.tellg()<16 || f.tellg()>64*1024*1024) return;
    std::vector<uint8_t> encoded(size_t(f.tellg()));
    f.seekg(0);
    if(!f.read(reinterpret_cast<char*>(encoded.data()),encoded.size())) return;
    if(Word(encoded.data())==0x4c534753 && Word(encoded.data()+4)>64*1024*1024) return;
    data_=native::DecodeSourceAsset(encoded);
  }
  Image Get(std::u16string_view name) const {
    if(data_.size()<16 || Word(data_.data())!=0x00425844u) return {};
    const size_t count=Word(data_.data()+4);
    if(count>(data_.size()-16)/32 || name.size()>512) return {};
    for(size_t i=0;i<count;++i) {
      const auto start=16+i*32;
      const auto* p=data_.data()+start;
      const size_t pos=start+Word(p+4);
      if(pos>data_.size() || (name.size()+1)*2>data_.size()-pos) continue;
      auto text=[&](size_t j) {
        char16_t c=char16_t(data_[pos+2*j]|(uint16_t(data_[pos+2*j+1])<<8));
        return char16_t(c>=u'A' && c<=u'Z' ? c+32 : c);
      };
      if(text(name.size())) continue;
      size_t j=0;
      while(j<name.size() && name[j]==text(j)) ++j;
      if(j!=name.size()) continue;
      const size_t size=Word(p+16),offset=start+Word(p+20);
      if(offset>data_.size() || size>data_.size()-offset) continue;
      return XuiArt::Decode({data_.data()+offset,size});
    }
    return {};
  }
 private:
  static uint32_t Word(const uint8_t* b) {
    return b[0]|uint32_t(b[1])<<8|uint32_t(b[2])<<16|uint32_t(b[3])<<24;
  }
  std::vector<uint8_t> data_;
};

// The resource directory is NOT in campaign order. Use the same packed
// mission list as the game, so reordered missions keep their own art.
class CampaignArt {
 public:
  explicit CampaignArt(const std::filesystem::path& root) : maps_(root/"MenuBg"/"Resource.Dxb") {
    std::ifstream f(root/"Mission"/"ReplaceList.Sgo",std::ios::binary|std::ios::ate);
    if(!f || f.tellg()<8 || f.tellg()>1024*1024) return;
    std::vector<uint8_t> bytes(size_t(f.tellg()));
    f.seekg(0);
    if(!f.read(reinterpret_cast<char*>(bytes.data()),bytes.size())) return;
    if(Word(bytes.data())==0x4c534753 && Word(bytes.data()+4)>1024*1024) return;
    auto data=native::DecodeSourceAsset(bytes);
    if(data.size()<28 || Word(data.data())!=0x004f4753u || Word(data.data()+4)<1) return;
    const size_t at=Word(data.data()+8);
    if(at>data.size()-12 || Word(data.data()+at)!=0) return;
    const size_t n=Word(data.data()+at+4),table=at+Word(data.data()+at+8);
    if(n>1024 || table>data.size() || n>(data.size()-table)/12) return;
    for(size_t i=0;i<n;++i) {
      auto p=data.data()+table+i*12;
      ids_.push_back(Word(p)==1?Word(p+8):0);
    }
  }
  Image Preview(size_t index) const {
    if(index>=ids_.size() || !ids_[index] || ids_[index]>9999) return {};
    auto id=std::to_string(ids_[index]);
    return maps_.Get(u"screen_"+std::u16string(id.begin(),id.end())+u".dds");
  }
  unsigned Number(unsigned id) const {
    auto found=std::find(ids_.begin(),ids_.end(),id);
    return found==ids_.end()?0:unsigned(found-ids_.begin())+1;
  }
 private:
  static uint32_t Word(const uint8_t* b) {
    return b[0]|uint32_t(b[1])<<8|uint32_t(b[2])<<16|uint32_t(b[3])<<24;
  }
  SystemArt maps_;
  std::vector<uint32_t> ids_;
};
}  // namespace edf::front
