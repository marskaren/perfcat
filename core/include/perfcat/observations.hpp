#pragma once
#include "common.hpp"
#include <regex>
#include <sstream>
#include <map>
#include <set>
#include <algorithm>
#include <cctype>
namespace perfcat {
// Each fact carries its own proof: a network/battery observation must not
// accidentally certify a previously unknown process or foreground state.
inline json condition_evidence(json facts,const json&target,uint64_t at){
 const auto identity=target.is_object()?target:json::object();
 json proof=facts.value("evidence",json::object());
 if(!proof.is_object()||proof.value("kind","")!="condition_v1")proof={{"kind","condition_v1"},{"observations",json::object()}};
 for(auto key:{"process_alive","device_valid","foreground","screen_on"})if(facts.contains(key))
  proof["observations"][key]={{"value",facts[key]},{"source",facts.value("source","unknown")},{"observed_host_ns",dec(at)},{"serial",identity.value("serial",json(nullptr))},{"package",identity.value("package",json(nullptr))},{"pid",identity.value("pid",json(nullptr))},{"start_ticks",identity.value("process_start_ticks",json(nullptr))},{"boot_id",identity.value("boot_id",json(nullptr))}};
 facts["evidence"]=std::move(proof);return facts;
}
inline json merge_condition_evidence(json base,const json&update){
 if(!update.is_object())return base;
 std::set<std::string> older;
 if(base.contains("evidence")&&base["evidence"].is_object()&&base["evidence"].value("kind","")=="condition_v1"&&update.contains("evidence")&&update["evidence"].is_object()&&update["evidence"].value("kind","")=="condition_v1"){
  const auto&before=base["evidence"]["observations"];const auto&after=update["evidence"]["observations"];
  for(auto it=after.begin();it!=after.end();++it)if(before.contains(it.key())&&number(it.value(),"observed_host_ns")<number(before[it.key()],"observed_host_ns"))older.insert(it.key());
 }
 for(auto it=update.begin();it!=update.end();++it){
  if(older.contains(it.key()))continue;
  if(it.key()=="evidence"&&it.value().is_object()&&it.value().value("kind","")=="condition_v1"&&base.contains("evidence")&&base["evidence"].is_object()&&base["evidence"].value("kind","")=="condition_v1")
   {for(auto p=it.value()["observations"].begin();p!=it.value()["observations"].end();++p)if(!older.contains(p.key()))base["evidence"]["observations"][p.key()]=p.value();}
  else base[it.key()]=it.value();
 }return base;
}
inline bool condition_proven(const json&span,const char*key){
 auto proof=span.value("evidence",json(nullptr));
 if(proof.is_object()&&proof.value("kind","")=="condition_v1"){
  auto observations=proof.value("observations",json::object());if(!observations.contains(key)||!span.contains(key))return false;
  const auto&p=observations[key];return p.value("value",json(nullptr))==span[key]&&span[key].is_boolean()&&p.value("source","")!="unknown"&&!p.value("source","").empty()&&p.contains("observed_host_ns");
 }
 // Archived records used textual or platform-specific evidence.
 if(proof.is_string()){auto text=proof.get<std::string>();auto first=text.find_first_not_of(" \t\r\n"),last=text.find_last_not_of(" \t\r\n");if(first==std::string::npos)return false;text=text.substr(first,last-first+1);std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return c<128?static_cast<char>(std::tolower(c)):static_cast<char>(c);});return text!="unknown"&&text!="未知"&&text!="unavailable"&&text!="not_available";}
 return proof.is_object()&&!proof.empty();
}
inline std::map<std::string,std::string> frame_context_sections(const std::string&raw,const std::string&token,const std::vector<std::string>&names){
 std::map<std::string,std::string> result;
 for(const auto&name:names){
  const auto marker=token+":"+name+"\n",ending=token+":end:"+name+":";
  auto start=raw.find(marker);if(start==std::string::npos)throw Error("frame_context","设备状态批次不完整");start+=marker.size();
  auto end=raw.find(ending,start);if(end==std::string::npos)throw Error("frame_context","设备状态批次缺少结束状态");
  auto status_end=raw.find('\n',end);if(status_end==std::string::npos)throw Error("frame_context","设备状态批次已截断");auto status=raw.substr(end+ending.size(),status_end-end-ending.size());
  if(status=="0")result[name]=raw.substr(start,end-start);else{result[name]="";result[name+":error"]=raw.substr(start,end-start);}
 }
 return result;
}
struct NativeFrameContextCost { unsigned commands{}, parallelism{}; };
inline std::optional<NativeFrameContextCost> native_frame_context_cost(const std::string&raw,const std::string&token){
 // Only the exact old-helper argument rejection authorizes a legacy retry.
 // A lost/truncated query must remain a source failure, never a second read.
 const auto trim=[](const std::string&text){const auto first=text.find_first_not_of(" \r\n\t");return first==std::string::npos?std::string{}:text.substr(first,text.find_last_not_of(" \r\n\t")-first+1);};
 if(trim(raw)=="perfcat-helper: unknown option")return {};
 auto header=frame_context_sections(raw,token,{"contract","cost"});
 if(header.contains("contract:error")||header.contains("cost:error"))throw Error("frame_context","设备帧状态批次头读取失败");
 if(trim(header.at("contract"))!="perfcat-frame-context-v1")throw Error("helper_protocol","设备帧状态批次协议不兼容");
 NativeFrameContextCost cost;std::istringstream input(header.at("cost"));std::string extra;
 if(!(input>>cost.commands>>cost.parallelism)||(input>>extra)||cost.commands<1||cost.commands>6||!cost.parallelism||cost.parallelism>3||cost.parallelism>cost.commands)
  throw Error("frame_context","设备帧状态批次执行数量无效");
 return cost;
}
inline bool frequency_core_valid(const json&core){return core.value("status",1)==0&&(core.value("online",json(0))==1||core.value("online",json(false))==true)&&number(core,"khz")>0;}
inline bool frequency_available(const json&fields){
 if(!fields.contains("9")||fields["9"].value("status",1)!=0||!fields["9"].contains("cores"))return false;
 for(const auto&core:fields["9"]["cores"])if(frequency_core_valid(core))return true;return false;
}
inline bool awake_interval(uint64_t boot_before,uint64_t mono_before,uint64_t boot_after,uint64_t mono_after){
 if(boot_after<=boot_before||mono_after<=mono_before)return false;
 auto boot=boot_after-boot_before,mono=mono_after-mono_before;
 return (boot>mono?boot-mono:mono-boot)<=50000000ULL;
}
inline std::set<std::string> resumed_packages(const std::string&activity){
 std::set<std::string> result;std::regex pattern(R"((?:mResumedActivity|topResumedActivity|mTopResumedActivity)[^\r\n]*? ([A-Za-z0-9_.]+)/[A-Za-z0-9_.$]+)");
 for(auto it=std::sregex_iterator(activity.begin(),activity.end(),pattern);it!=std::sregex_iterator{};++it)result.insert((*it)[1].str());return result;
}
inline json target_foreground(const std::string&activity,const std::string&package){
 auto resumed=resumed_packages(activity);return resumed.empty()?json(nullptr):json(resumed.contains(package));
}
inline json target_screen_on(const std::string&power){
 // Wakefulness is auxiliary state, not proof that a new frame was presented.
 // Keep vendor aliases here rather than making a particular dump key required.
 static const std::regex pattern(R"(^[ \t]*(?:mWakefulness|getWakefulnessLocked\(\))[ \t]*=[ \t]*(Awake|Asleep|Dozing|Dreaming)[ \t\r]*$)");
 std::optional<bool> observed;
 std::istringstream stream(power);std::string line;std::smatch match;
 while(std::getline(stream,line))if(std::regex_match(line,match,pattern)){
  const bool awake=match[1]=="Awake"||match[1]=="Dreaming";
  if(observed&&*observed!=awake)return nullptr;
  observed=awake;
 }
 return observed?json(*observed):json(nullptr);
}
inline json target_screen_on_proto(const std::string&bytes){
 // Strictly parse AOSP PowerManagerServiceDumpProto top-level field 3 (wakefulness).
 // Wakefulness enum: 0=ASLEEP, 1=AWAKE, 2=DREAMING, 3=DOZING.
 // Never use field 5 (is_powered). Missing/wrong wire type/unknown enum/conflicting
 // duplicate/malformed bytes return nullptr so callers fall back to text dumpsys power.
 constexpr size_t max_bytes=256*1024;
 if(bytes.empty()||bytes.size()>max_bytes)return nullptr;
 const auto*data=reinterpret_cast<const uint8_t*>(bytes.data());
 const size_t len=bytes.size();
 auto read_varint=[&](size_t&at,uint64_t&val)->bool{
  val=0;
  for(unsigned shift=0;shift<70;shift+=7){
   if(at>=len)return false;
   const uint8_t b=data[at++];
   if(shift==63&&b>1)return false;
   val|=uint64_t(b&0x7fu)<<shift;
   if(!(b&0x80u))return true;
  }
  return false;
 };
 std::optional<uint64_t> observed_enum;
 size_t pos=0,field_count=0;
 while(pos<len){
  if(++field_count>65536)return nullptr;
  uint64_t tag=0;
  if(!read_varint(pos,tag)||tag<8||(tag>>3)>0x1fffffffULL)return nullptr;
  const uint32_t fid=static_cast<uint32_t>(tag>>3);
  const uint32_t wire=static_cast<uint32_t>(tag&7ULL);
  if(wire==0){
   uint64_t val=0;
   if(!read_varint(pos,val))return nullptr;
   if(fid==3){
    if(val>3)return nullptr;
    if(observed_enum&&*observed_enum!=val)return nullptr;
    observed_enum=val;
   }
  }else if(wire==1){
   if(fid==3||len-pos<8)return nullptr;
   pos+=8;
  }else if(wire==2){
   if(fid==3)return nullptr;
   uint64_t slen=0;
   if(!read_varint(pos,slen)||slen>len-pos)return nullptr;
   pos+=static_cast<size_t>(slen);
  }else if(wire==5){
   if(fid==3||len-pos<4)return nullptr;
   pos+=4;
  }else{
   return nullptr;
  }
 }
 if(!observed_enum)return nullptr;
 return json(*observed_enum==1||*observed_enum==2);
}
inline json frame_context_conditions(const std::map<std::string,std::string>& context,const json& target,uint64_t begin){
 const auto value=[&](const std::string& name)->const std::string&{static const std::string empty;auto it=context.find(name);return it==context.end()?empty:it->second;};
 json screen_on=nullptr;
 if(context.contains("power_proto")&&!context.contains("power_proto:error"))screen_on=target_screen_on_proto(value("power_proto"));
 if(screen_on.is_null()&&context.contains("power")&&!context.contains("power:error"))screen_on=target_screen_on(value("power"));
 json facts={{"foreground",target_foreground(value("activity"),target.at("package"))},{"screen_on",screen_on},{"process_alive",nullptr},{"evidence","adb_read_only_conditions_v1"},{"observed_host_ns",dec(begin)}};
 const auto& stat=value("process");
 auto end=stat.rfind(')');
 if(end!=std::string::npos && end+2<=stat.size()){
  std::istringstream fields(stat.substr(end+2));std::string field;
  for(unsigned n=3;n<=22 && fields>>field;++n)if(n==22)facts["process_alive"]=field==target.at("process_start_ticks").get<std::string>();
 }else if(value("process:error").find("No such file")!=std::string::npos)facts["process_alive"]=false;
 return facts;
}
inline bool frame_conditions_observed(const json&evidence){
 // A verified visible target surface and its fresh presentation history are
 // direct evidence. Unknown auxiliary state must not veto that observation.
 // Explicit negative states still close the observation window.
 return evidence.value("process_alive",json(nullptr))==true&&
        evidence.value("owner_verified",json(nullptr))==true&&
        evidence.value("visible",json(nullptr))!=false&&
        evidence.value("foreground",json(nullptr))!=false&&
        evidence.value("screen_on",json(nullptr))!=false;
}
inline std::set<std::string> main_pids(const std::string&text){
 std::istringstream stream(text);std::set<std::string> pids;std::string pid;
 while(stream>>pid){if(pid.empty()||pid.find_first_not_of("0123456789")!=std::string::npos)throw Error("pid_invalid","无法确认主进程身份");pids.insert(pid);}
 return pids;
}
inline std::string unique_main_pid(const std::string&text){
 auto pids=main_pids(text);
 if(pids.size()>1)throw Error("ambiguous_process","多个用户或工作资料同时运行此应用，无法唯一绑定目标；请只保留待测实例后重试");
 return pids.empty()?"":*pids.begin();
}
inline uint64_t process_uid(const std::string&status){
 std::regex pattern(R"((?:^|\n)Uid:\s+([0-9]+)\s+([0-9]+)\s+([0-9]+)\s+([0-9]+))");std::smatch m;
 if(!std::regex_search(status,m,pattern)||m[1]!=m[2]||m[1]!=m[3]||m[1]!=m[4])throw Error("process_uid","无法核验进程实际UID");return std::stoull(m[1].str());
}
}
