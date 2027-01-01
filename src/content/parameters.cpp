#include "parameters.h"
#include <stdexcept>
namespace edf::content {
namespace {
bool Table(Bytes b,size_t p,size_t count,size_t stride) {
  return p<=b.size() && count<=(b.size()-p)/stride && count<=1000000;
}
}
Field::Field(Bytes b,size_t offset,bool big):bytes_(b),p_(offset),big_(big) {
  if(!Table(b,offset,1,12)) throw std::runtime_error("truncated SGO field");
  type_=Word(b,p_,big);
  count_=Word(b,p_+4,big);
  data_=Word(b,p_+8,big);
  if(type_==0 && !Table(b,p_+data_,count_,12)) throw std::runtime_error("bad SGO array bounds");
}
Field Field::Child(size_t i) const {
  if(!valid() || type_!=0 || i>=count_) return {};
  return Field(bytes_,p_+data_+i*12,big_);
}
std::optional<float> Field::Number() const {
  if(!valid()) return {};
  if(type_==1) return float(std::bit_cast<int32_t>(data_));
  if(type_==2) {
    const auto f=std::bit_cast<float>(data_);
    if(std::isfinite(f)) return f;
  }
  return {};
}
Bytes Field::Blob() const {
  if(type_!=4 || !valid() || !count_) return {};
  const auto begin=p_+data_;
  if(begin>bytes_.size() || count_>bytes_.size()-begin) throw std::runtime_error("truncated SGO data");
  return bytes_.subspan(begin,count_);
}
std::string Field::Text(size_t limit) const {
  if(!valid() || type_!=3 || !count_) return {};
  return Utf16(bytes_,p_+data_,big_,limit);
}
Parameters::Parameters(Bytes b):bytes_(b),big_(!b.empty() && b[0]==0) {
  if(b.size()<32 || Word(b,0,big_)!=0x004f4753 || Word(b,4,big_)!=0x102)
    throw std::runtime_error("unsupported SGO version");
  count_=Word(b,8,big_); values_=Word(b,12,big_);
  names_=Word(b,16,big_); labels_=Word(b,20,big_);
  if(!Table(b,values_,count_,12) || !Table(b,labels_,names_,8))
    throw std::runtime_error("bad SGO index bounds");
}
std::string Parameters::Name(size_t i) const {
  if(i>=names_) return {};
  const auto p=labels_+i*8;
  return Utf16(bytes_,p+Word(bytes_,p,big_),big_);
}
uint32_t Parameters::Index(size_t i) const {
  if(i>=names_) return ~0u;
  return Word(bytes_,labels_+i*8+4,big_);
}
Field Parameters::Value(size_t i) const {
  if(i>=count_) return {};
  return Field(bytes_,values_+i*12,big_);
}
Field Parameters::Get(std::string_view name) const {
  for(size_t i=0;i<names_;++i) if(Name(i)==name) return Value(Index(i));
  return {};
}
} // namespace edf::content
