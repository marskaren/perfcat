#include "perfcat/adb.hpp"
#include <algorithm>
#include <regex>
#include <sstream>
#include "perfcat/observations.hpp"
#include "perfcat/helper.hpp"
#include "perfcat/frametimeline.hpp"
#include "perfcat/target_watch.hpp"
#include "perfcat/wireless.hpp"
namespace perfcat {
static std::string trim(std::string s){while(!s.empty()&&isspace(static_cast<unsigned char>(s.back())))s.pop_back();size_t i=0;while(i<s.size()&&isspace(static_cast<unsigned char>(s[i])))i++;return s.substr(i);}
void Adb::validate_token(const std::string&s,bool package){if(s.empty()||s.size()>200||!std::all_of(s.begin(),s.end(),[&](unsigned char c){return isalnum(c)||c=='_'||c=='-'||c=='.'||(!package&&(c==':'||c=='['||c==']'));}))throw Error("invalid_target","设备或应用标识无效");}
std::string Adb::command(const std::vector<std::string>&args,uint32_t timeout)const{
 check();cost("adb_host_processes");cost("adb_requests");auto began=host_now_ns();
 try{
  auto r=run_process(exe_,args,timeout,4*1024*1024,[this]{return cancelled();});check();
  cost("adb_response_bytes",r.out.size()+r.err.size());cost("adb_duration_ns",host_now_ns()-began);
  if(r.timed_out)throw Error("adb_timeout","设备读取超时，请检查 USB 或 Wi-Fi 连接");
  if(r.exit_code!=0)throw Error("adb_failed",r.err.empty()?r.out:r.err);return r.out;
 }catch(...){cost("adb_errors");throw;}
}
std::string Adb::shell(const std::string&serial,const std::vector<std::string>&args,uint32_t timeout)const{validate_token(serial);std::vector<std::string>a={"-s",serial,"shell"};a.insert(a.end(),args.begin(),args.end());return command(a,timeout);}
json Adb::devices()const{auto out=command({"devices","-l"});json devices=json::array();std::istringstream lines(out);std::string line;while(std::getline(lines,line)){if(line.starts_with("List of devices")||trim(line).empty()||line.starts_with("*"))continue;std::istringstream fields(line);std::string serial,state,token;fields>>serial>>state;if(serial.empty()||state.empty())continue;json d={{"serial",serial},{"state",state},{"model",""},{"transport_id",""}};while(fields>>token){auto pos=token.find(':');if(pos!=std::string::npos){auto key=token.substr(0,pos);if(key=="model"||key=="transport_id")d[key]=token.substr(pos+1);}}d["transport"]=serial.find(':')!=std::string::npos||serial.find("._tcp")!=std::string::npos?"wifi":"usb";devices.push_back(d);}return {{"devices",devices}};}
#include "adb_wireless.inc"
#include "adb_battery_api.inc"
json Adb::apps(const std::string&serial,bool include_system)const{
 validate_token(serial);std::vector<std::string> args={"pm","list","packages"};if(!include_system)args.push_back("-3");auto out=shell(serial,args);json apps=json::array();std::istringstream lines(out);std::string line;
 while(std::getline(lines,line)){line=trim(line);if(line.starts_with("package:")){auto p=line.substr(8);apps.push_back({{"package",p},{"name",p},{"version_name",nullptr},{"version_code",nullptr}});}}
 std::set<std::string> resumed;try{resumed=resumed_packages(shell(serial,{"dumpsys","activity","activities"}));}catch(const Error&){}
 return {{"apps",apps},{"foreground_package",resumed.size()==1?*resumed.begin():""},{"foreground_packages",resumed}};
}
json Adb::watch_target(const json&previous)const{
 auto serial=previous.at("serial").get<std::string>(),package=previous.at("package").get<std::string>(),token="PERFCAT_WATCH_"+unique_id();
 auto script=target_watch_script(package,token,previous.value("pinned_pid",""));std::string quoted="'";for(char c:script)quoted+=c=='\''?"'\\''":std::string(1,c);quoted+="'";
 auto requested=host_now_ns();auto raw=shell(serial,{"sh","-c",quoted},3000);auto received=host_now_ns();cost("target_checks");cost("device_source_reads",9);raw.erase(std::remove(raw.begin(),raw.end(),'\r'),raw.end());
 auto result=parse_target_watch(previous,frame_context_sections(raw,token,target_watch_sections),requested,received);result["watch_cost"]={{"adb_host_processes",1},{"adb_protocol_requests",1},{"device_source_read_commands",9},{"static_field_reads",0},{"application_version_period_ms",5000},{"response_bytes",dec(raw.size())}};return result;
}
json Adb::recheck_target(const json&previous)const{
 auto result=watch_target(previous);
 if(result.value("boot_id","")!=previous.value("boot_id","")||result.value("version_code","")!=previous.value("version_code",""))throw Error("target_changed","设备或应用版本已变化，请重新选择目标");
 if(!result.value("process_alive",false))throw Error("app_not_running","请在手机上打开所选应用");
 return result;
}
json Adb::target(const std::string&serial,const std::string&package,bool require_running,const std::string& pinned,const json& expected_candidate)const{
 validate_token(serial);validate_token(package,true);
 std::string transport="disconnected";auto listed=devices();for(auto&d:listed["devices"])if(d["serial"]==serial)transport=d["state"];
 if(transport!="device")throw Error("device_"+transport,transport=="unauthorized"?"请在手机上允许USB调试":"原设备未连接或离线，等待重新连接");
 const auto token="PERFCAT_INSPECT_"+unique_id();auto script=target_inspect_script(package,token);
 std::string quoted="'";for(char c:script)quoted+=c=='\''?"'\\''":std::string(1,c);quoted+="'";
 auto request=host_now_ns();auto raw=shell(serial,{"sh","-c",quoted},5000);auto end=host_now_ns();
 raw.erase(std::remove(raw.begin(),raw.end(),'\r'),raw.end());
 auto parts=frame_context_sections(raw,token,{"boot_before","boot_after","package","pid","hardware_serial","build_fingerprint","sdk","abi_list","model","android_version","abi","page_size"});
 auto boot=trim(parts.at("boot_before"));
 if(!std::regex_match(boot,std::regex("[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}"))||boot!=trim(parts.at("boot_after")))throw Error("device_identity","无法确认设备启动身份");
 json identity={{"serial",serial},{"package",package},{"boot_id",boot},{"transport",serial.find(':')!=std::string::npos||serial.find("._tcp")!=std::string::npos?"wifi":"usb"}};
 for(auto key:{"hardware_serial","build_fingerprint","sdk","abi_list","model","android_version","abi","page_size"})identity[key]=trim(parts.at(key));
 auto sdk=identity["sdk"].get<std::string>();
 if(!std::regex_match(sdk,std::regex("[0-9]{1,3}"))||std::stoi(sdk)<29||identity["abi_list"].get<std::string>().find("arm64-v8a")==std::string::npos)throw Error("unsupported_device","需要 Android API 29 及以上和 arm64-v8a");
 const auto pids=main_pids(parts.at("pid"));parts["pid"]="";
 const auto reads=12+4*pids.size();cost("target_checks");cost("device_source_reads",reads);
 identity["target_cost"]={{"adb_host_processes",2},{"adb_protocol_requests",2},{"static_field_reads",8},{"device_source_read_commands",reads},{"response_bytes",dec(raw.size())}};
 auto result=parse_target_watch(identity,parts,request,end);
 if(result["version_code"]==""){if(require_running)throw Error("package_missing","手机上未找到选定应用");return result;}
 json candidates=json::array();bool matched=false,unstable=false;
 for(const auto& pid:pids){
  if(raw.find(token+":gone_"+pid+"\n")!=std::string::npos)continue;
  if(!std::regex_match(pid,std::regex("[1-9][0-9]{0,9}")))throw Error("pid_invalid","PID 无效");
  for(auto key:{"stat_before","status","cmdline","stat_after"}){
   auto section=std::string(key)+"_"+pid;parts[key]=frame_context_sections(raw,token,{section}).at(section);
  }
  parts["pid"]=pid;json observed;
  try{observed=parse_target_watch(identity,parts,request,end);}catch(const Error& e){
   if(pinned.empty()||e.code!="process_identity")throw;
   unstable=true;continue;
  }
  candidates.push_back({{"pid",pid},{"boot_id",boot},{"uid",observed.at("uid")},{"user_id",observed.at("user_id")},{"cmdline",package},{"start_ticks",observed.at("process_start_ticks")},{"process_start_ticks",observed.at("process_start_ticks")}});
  if((pinned.empty()||pinned==pid)&&(!expected_candidate.is_object()||expected_candidate==candidates.back())){
   result=std::move(observed);matched=true;
  }
 }
 const bool changed=!pinned.empty()&&!matched&&!candidates.empty();
 if((pinned.empty()&&candidates.size()>1)||changed){Error e("ambiguous_process",changed?"应用进程实例已变化，请重新选择":"请选择要采集的应用进程");e.candidates=std::move(candidates);throw e;}
 if(candidates.empty()&&unstable)throw Error("process_identity","无法核实进程实例，请重新选择目标");
 if(candidates.empty()&&require_running)throw Error("app_not_running","请在手机上打开所选应用，打开后自动复查");
 if(!pinned.empty())result["pinned_pid"]=pinned;
 return result;
}
#include "adb_deployment.inc"
void Adb::cleanup(const std::string&serial,const std::string&session)const{validate_token(serial);validate_token(session);std::string dir="/data/local/tmp/perfcat/v1/"+session;shell(serial,{"rm","-f",dir+"/perfcat-helper"},2000);shell(serial,{"rmdir",dir},2000);}
bool deployment_in_use(const std::string&process_listing,const std::string&deployment){
 const auto path="/data/local/tmp/perfcat/v1/"+deployment+"/perfcat-helper";
 std::istringstream processes(process_listing);std::string line;bool header=false;
 while(std::getline(processes,line)){
  std::istringstream args(line);std::string pid,executable;if(!(args>>pid))continue;
  if(pid=="PID"){header=true;continue;}
  if(!std::all_of(pid.begin(),pid.end(),[](unsigned char c){return std::isdigit(c);})||!(args>>executable))throw Error("cleanup_evidence","无法完整核实远端采集进程，保留运行目录");
  // Android ps may display only argv[0]'s basename. The shell parent keeps
  // the full path; a helper child proves ownership through its exact session.
  if(line.find(path)!=std::string::npos)return true;
  if(executable=="perfcat-helper"){
   std::string previous,word;while(args>>word){if(previous=="--session"&&word==deployment)return true;previous=std::move(word);}
  }
 }
 if(!header)throw Error("cleanup_evidence","远端进程列表不完整，保留运行目录");
 return false;
}
bool Adb::cleanup_if_inactive(const std::string&serial,const std::string&deployment)const{
 validate_token(serial);
 if(deployment.empty()||deployment.size()>160||!std::all_of(deployment.begin(),deployment.end(),[](unsigned char c){return std::isalnum(c)||c=='_'||c=='-';}))throw Error("invalid_deployment","清理任务身份无效");
 const auto dir="/data/local/tmp/perfcat/v1/"+deployment,path=dir+"/perfcat-helper";
 if(deployment_in_use(shell(serial,{"ps","-A","-w","-o","PID,ARGS"},2000),deployment))return false;
 if(!cleanup_frametimeline(*this,serial,deployment))return false;
 // The exact deployment belongs to a finished task. Never kill by name or scan/delete other directories.
 shell(serial,{"if","[","-d",dir,"];","then","rm","-f",path,"&&","rmdir",dir,";","fi"},2000);
 return true;
}
}
