#pragma once
#include "jank.hpp"
#include "frame_metrics.hpp"
#include <set>
namespace perfcat {
inline const std::vector<std::string> tool_frame_columns={"tool_jank","tool_big_jank","tool_jank_epoch","tool_jank_status","tool_jank_prev3_sum_ns"};
inline bool supported_frame_columns(const std::set<std::string>&columns,int version){
 std::set<std::string> expected{"sequence","host_ns","timestamp_ns","interval_ns","slow","segment"};
 if(version==1&&columns==expected)return true;
 for(auto group:std::vector<std::vector<std::string>>{{"host_lower_ns","host_upper_ns","interval_valid"},{"budget_boundary","condition_id"},{"jank","jank_evidence"}}){expected.insert(group.begin(),group.end());if(version==1&&columns==expected)return true;}
 expected.insert(tool_frame_columns.begin(),tool_frame_columns.end());return version==2&&columns==expected;
}
inline void validate_tool_frame(const json&f,const std::set<std::string>&selected){
 auto fail=[](){throw Error("tool_jank_evidence","工具 Jank 字段、选择或逐帧证据不一致");};
 const bool enabled=selected.contains("tool_jank")||selected.contains("tool_big_jank");
 auto status=f.value("tool_jank_status",json(nullptr));
 if(!enabled){for(auto&key:tool_frame_columns)if(f.contains(key)&&!f[key].is_null())fail();return;}
 if(!status.is_string()||!tool_jank_status_valid(status.get<std::string>()))fail();
 if(!f.contains("tool_jank_epoch")||!f["tool_jank_epoch"].is_string())fail();
 const auto epoch=f["tool_jank_epoch"].get<std::string>();if(epoch.empty()||epoch.find_first_not_of("0123456789")!=std::string::npos)fail();number(f,"tool_jank_epoch");
 for(auto key:{"tool_jank","tool_big_jank"}){
  const auto v=f.value(key,json(nullptr));if(!selected.contains(key)){if(!v.is_null())fail();continue;}
  if(status!="classified"){if(!v.is_null())fail();continue;}
  if((!v.is_boolean()&&!v.is_number_integer())||(v!=true&&v!=false&&v!=0&&v!=1))fail();
  auto t=number(f,"interval_ns"),sum=number(f,"tool_jank_prev3_sum_ns");
  auto valid=f.value("interval_valid",json(nullptr));
  if(!t||t>uint64_t(INT64_MAX)/12||!sum||sum>uint64_t(INT64_MAX)/2||(valid!=true&&valid!=1))fail();
  bool expected=3*t>2*sum&&(std::string(key)=="tool_big_jank"?t>125000000ULL:12*t>1000000000ULL);
  if((v==true||v==1)!=expected)fail();
 }
}
}
