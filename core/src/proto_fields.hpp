#pragma once
#include "perfcat/common.hpp"
#include <span>
namespace perfcat::proto_wire {
struct Field {uint32_t id{},wire{};uint64_t value{};std::span<const uint8_t> bytes;};
inline bool varint(std::span<const uint8_t>b,size_t&at,uint64_t&v){v=0;size_t start=at;for(unsigned shift=0;shift<70;shift+=7){if(at==b.size()){at=start;return false;}auto c=b[at++];if(shift==63&&c>1)throw Error("frametimeline_proto","Perfetto varint overflow");v|=uint64_t(c&127)<<shift;if(!(c&128))return true;}throw Error("frametimeline_proto","Invalid Perfetto varint");}
inline std::vector<Field> fields(std::span<const uint8_t>b){std::vector<Field>r;size_t p=0;while(p<b.size()){uint64_t key=0,n=0;if(!varint(b,p,key)||key<8||key>>3>0x1fffffff)throw Error("frametimeline_proto","Invalid Perfetto field");Field f{static_cast<uint32_t>(key>>3),static_cast<uint32_t>(key&7)};
 if(f.wire==0){if(!varint(b,p,f.value))throw Error("frametimeline_proto","Truncated Perfetto integer");}
 else{if(f.wire==2){if(!varint(b,p,n))throw Error("frametimeline_proto","Truncated Perfetto length");}else if(f.wire==1)n=8;else if(f.wire==5)n=4;else throw Error("frametimeline_proto","Unsupported Perfetto wire type");if(n>b.size()-p)throw Error("frametimeline_proto","Truncated Perfetto field");f.bytes=b.subspan(p,static_cast<size_t>(n));p+=static_cast<size_t>(n);}r.push_back(f);if(r.size()>65536)throw Error("frametimeline_limit","Too many Perfetto fields");}return r;}
inline const Field* find(const std::vector<Field>&f,uint32_t id){for(auto it=f.rbegin();it!=f.rend();++it)if(it->id==id)return &*it;return nullptr;}
inline uint64_t integer(const std::vector<Field>&f,uint32_t id,uint64_t fallback=0){auto p=find(f,id);if(!p)return fallback;if(p->wire!=0)throw Error("frametimeline_proto","Wrong Perfetto integer type");return p->value;}
inline std::string string_field(const std::vector<Field>&f,uint32_t id){auto p=find(f,id);if(!p)return {};if(p->wire!=2||p->bytes.size()>4096)throw Error("frametimeline_proto","Invalid Perfetto string");return {reinterpret_cast<const char*>(p->bytes.data()),p->bytes.size()};}
} // namespace perfcat::proto_wire
