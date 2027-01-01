#include "local_catalog.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace edf::content {
uint32_t Word(Bytes b,size_t p,bool big) {
  if(p>b.size() || b.size()-p<4) throw std::runtime_error("truncated 32-bit field");
  const auto* v=b.data()+p;
  if(big) return uint32_t(v[0])<<24 | uint32_t(v[1])<<16 | uint32_t(v[2])<<8 | v[3];
  return uint32_t(v[3])<<24 | uint32_t(v[2])<<16 | uint32_t(v[1])<<8 | v[0];
}

std::string Utf16(Bytes b,size_t p,bool big,size_t max_chars) {
  std::string s;
  unsigned lead=0;
  if(p>b.size()) throw std::runtime_error("bad text offset");
  for(size_t i=0;i<=max_chars && b.size()-p>=2;++i,p+=2) {
    uint32_t c=(unsigned(b[p+!big])<<8)+b[p+big];
    if(!c && !lead) return s;
    if(lead) {
      if(c<0xdc00 || c>0xdfff) throw std::runtime_error("missing low surrogate");
      c=0x10000+((lead-0xd800)<<10)+(c-0xdc00);
      lead=0;
    } else if(c>=0xd800 && c<=0xdbff) { lead=c; continue; }
    else if(c>=0xdc00 && c<=0xdfff) throw std::runtime_error("missing high surrogate");
    if(c<0x80) { s+=char(c); continue; }
    if(c<0x800) s+=char(0xc0|(c>>6));
    else {
      if(c<0x10000) s+=char(0xe0|(c>>12));
      else { s+=char(0xf0|(c>>18)); s+=char(0x80|((c>>12)&63)); }
      s+=char(0x80|((c>>6)&63));
    }
    s+=char(0x80|(c&63));
  }
  throw std::runtime_error("unterminated or excessive UTF-16 name");
}

namespace {
// Both variants are dictionary compression. CMPL uses a big-endian length
// and packs the 12-bit ring offset before the 4-bit match length.
std::vector<uint8_t> Cmpl(Bytes b,size_t limit) {
  if(b.size()<8 || std::memcmp(b.data(),"CMPL",4)) throw std::runtime_error("invalid CMPL signature");
  const size_t n=Word(b,4,true);
  if(n>limit || n>(b.size()-8)*9ull) throw std::runtime_error("invalid CMPL output size");
  std::vector<uint8_t> out(n);
  std::array<uint8_t,4096> ring{};
  size_t source=8,head=4078,dest=0;
  auto byte=[&] {
    if(source>=b.size()) throw std::runtime_error("truncated CMPL packet");
    return b[source++];
  };
  auto emit=[&](uint8_t c) {
    out[dest++]=c;
    ring[head++&4095]=c;
  };
  while(dest<n) {
    const auto flags=byte();
    for(unsigned j=0;j<8 && dest<n;++j) {
      if(flags&(1u<<j)) { emit(byte()); continue; }
      const auto high=byte(),low=byte();
      const size_t length=(low&15)+3;
      size_t read=(size_t(high)<<4)+(low>>4);
      if(length>n-dest) throw std::runtime_error("CMPL match exceeds output");
      for(size_t k=0;k<length;++k) emit(ring[read++&4095]);
    }
  }
  return out;
}

// CRILAYLA stores a 256-byte header verbatim. Decode the rest from
// end to beginning with a bounded bit reader and overlapping backreferences.
std::vector<uint8_t> Layla(Bytes b,size_t limit) {
  if(b.size()<272 || std::memcmp(b.data(),"CRILAYLA",8)) throw std::runtime_error("invalid CRILAYLA header");
  const size_t n=Word(b,8),encoded=Word(b,12);
  if(n+256>limit || encoded>b.size()-272 || n>encoded*256ull)
    throw std::runtime_error("invalid CRILAYLA length");
  std::vector<uint8_t> out(n+256);
  size_t p=16+encoded,w=out.size();
  std::memcpy(out.data(),b.data()+p,256);
  uint32_t pool=0,bits=0;
  auto take=[&](unsigned count) {
    while(bits<count) {
      if(p<=16) throw std::runtime_error("truncated CRILAYLA match");
      pool=(pool<<8)|b[--p];
      bits+=8;
    }
    bits-=count;
    return (pool>>bits)&((1u<<count)-1);
  };
  while(w>256) {
    if(!take(1)) { out[--w]=uint8_t(take(8)); continue; }
    const auto distance=3+take(13);
    if(distance>out.size()-w) throw std::runtime_error("CRILAYLA reference outside history");
    size_t count=3;
    for(unsigned width:{2u,3u,5u,8u}) {
      auto extra=take(width);
      count+=extra;
      if(extra!=(1u<<width)-1) break;
      if(width==8) while(extra==255) {
        extra=take(8); count+=extra;
        if(count>w-256) throw std::runtime_error("CRILAYLA run exceeds output");
      }
    }
    if(count>w-256) throw std::runtime_error("CRILAYLA match exceeds output");
    for(size_t i=0;i<count;++i) { --w; out[w]=out[w+distance]; }
  }
  return out;
}
}
std::vector<uint8_t> Decode(Encoding e,Bytes bytes,size_t limit) {
  if(e==Encoding::Cmpl) return Cmpl(bytes,limit);
  if(e==Encoding::CriLayla) return Layla(bytes,limit);
  if(bytes.size()>limit) throw std::runtime_error("record exceeds byte budget");
  return {bytes.begin(),bytes.end()};
}
} // namespace edf::content
