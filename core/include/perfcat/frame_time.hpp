#pragma once
#include "common.hpp"
#include <optional>
#include <numeric>
namespace perfcat {
inline constexpr const char* frame_time_contract="device_monotonic_fixed_epoch_v1";
inline constexpr const char* frame_analysis_algorithm="perfcat-analysis-v3";
inline bool device_frame_time(const json& record){return record.value("frame_time_contract","")==frame_time_contract;}
inline bool frame_clock_discontinuity(uint64_t before_boot,uint64_t before_mono,uint64_t boot,uint64_t mono){
 if(boot<before_boot||mono<before_mono)return true;
 auto boot_delta=boot-before_boot,mono_delta=mono-before_mono;
 return (boot_delta>mono_delta?boot_delta-mono_delta:mono_delta-boot_delta)>50000000ULL;
}
// A calibration is alignment evidence, not a new measurement clock. Keep one
// affine offset for a physical segment. Device deltas are therefore unchanged.
// Bounds remain the current measured PC bounds; they are never narrowed here.
class FrameTimeAxis {
 std::string epoch_;
 std::optional<int64_t> offset_;
public:
 void reset(){epoch_.clear();offset_.reset();}
 uint64_t map(uint64_t device,int64_t lower,int64_t upper,const std::string&epoch){
  if(device>INT64_MAX||upper<lower)throw Error("clock_range","Invalid frame clock bounds");
  if(!offset_||epoch_!=epoch){offset_=std::midpoint(lower,upper);epoch_=epoch;}
  if((*offset_>0&&device>uint64_t(INT64_MAX-*offset_))||(*offset_<0&&device<uint64_t(-(*offset_+1))+1))throw Error("clock_range","Frame analysis clock overflow");
  return static_cast<uint64_t>(static_cast<int64_t>(device)+*offset_);
 }
 int64_t offset()const{return offset_.value_or(0);}
};
inline std::string tool_frame_context(uint64_t generation,uint64_t segment,const json&raw,const json&condition){
 // Neither a scene name, refresh estimate nor a target budget is a physical
 // discontinuity. Applicability changes still create their own algorithm epoch.
 return dec(generation)+"/"+dec(segment)+"/"+raw.value("source","")+"/"+raw.value("layer_name","")+"/"+(condition.value("update_expectation","unknown")=="on_demand"?"on_demand":"applicable");
}
}
