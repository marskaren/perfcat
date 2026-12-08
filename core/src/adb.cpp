#include "perfcat/adb.hpp"
#include <algorithm>
#include <cstdlib>
#include <regex>
#include <sstream>
#include "perfcat/observations.hpp"
#include "perfcat/helper.hpp"
#include "perfcat/frametimeline.hpp"
#include "perfcat/target_watch.hpp"
#include "perfcat/wireless.hpp"
namespace perfcat {
static std::string trim(std::string s){while(!s.empty()&&isspace(static_cast<unsigned char>(s.back())))s.pop_back();size_t i=0;while(i<s.size()&&isspace(static_cast<unsigned char>(s[i])))i++;return s.substr(i);}
static std::string read_env(const char*name){
#ifdef _WIN32
 char* buf=nullptr;size_t len=0;
 if(_dupenv_s(&buf,&len,name)==0&&buf){std::string v(buf);std::free(buf);return v;}
 return {};
#else
 const char* env=std::getenv(name);return env?std::string(env):std::string();
#endif
}
static std::optional<uint16_t> parse_port_str(const std::string&s){
 if(s.empty())return std::nullopt;
 char* end=nullptr;unsigned long value=std::strtoul(s.c_str(),&end,10);
 if(end&&*end=='\0'&&value>=1&&value<=65535)return static_cast<uint16_t>(value);
 return std::nullopt;
}
AdbEndpoint Adb::default_adb_endpoint(){
 // Follow AOSP adb client precedence: ADB_SERVER_SOCKET > (ANDROID_ADB_SERVER_ADDRESS, ANDROID_ADB_SERVER_PORT) > localhost:5037.
 // Support both IPv4/hostname and bracketed IPv6 tcp:[::1]:<port>; mark non-TCP/malformed specs explicitly unsupported.
 const auto sock=trim(read_env("ADB_SERVER_SOCKET"));
 if(!sock.empty()){
  if(!sock.starts_with("tcp:"))return {"localhost",5037,false,sock};
  const auto spec=sock.substr(4);
  if(spec.starts_with('[')){
   const auto close=spec.find(']');
   if(close==std::string::npos||close<=1||close+2>spec.size()||spec[close+1]!=':')return {"localhost",5037,false,sock};
   const auto host=spec.substr(1,close-1),port_s=spec.substr(close+2);
   auto p=parse_port_str(port_s);
   if(!p||host.find_first_of(" \t\r\n[]")!=std::string::npos)return {"localhost",5037,false,sock};
   return {host,*p,true,{}};
  }
  const auto colon=spec.rfind(':');
  if(colon==std::string::npos){
   auto p=parse_port_str(spec);
   return p?AdbEndpoint{"localhost",*p,true,{}}:AdbEndpoint{"localhost",5037,false,sock};
  }
  const auto host=spec.substr(0,colon),port_s=spec.substr(colon+1);
  auto p=parse_port_str(port_s);
  if(!p||host.empty()||host.find_first_of(" \t\r\n:[]")!=std::string::npos)return {"localhost",5037,false,sock};
  return {host,*p,true,{}};
 }
 auto addr=trim(read_env("ANDROID_ADB_SERVER_ADDRESS"));
 if(addr.starts_with('[')&&addr.ends_with(']')&&addr.size()>2)addr=addr.substr(1,addr.size()-2);
 if(!addr.empty()&&addr.find_first_of(" \t\r\n[]")!=std::string::npos)return {"localhost",5037,false,addr};
 const std::string host=addr.empty()?"localhost":addr;
 const auto port_env=trim(read_env("ANDROID_ADB_SERVER_PORT"));
 if(!port_env.empty()){
  auto p=parse_port_str(port_env);
  return p?AdbEndpoint{host,*p,true,{}}:AdbEndpoint{"localhost",5037,false,"ANDROID_ADB_SERVER_PORT="+port_env};
 }
 return {host,5037,true,{}};
}
uint16_t Adb::default_adb_server_port(){
 return default_adb_endpoint().port;
}
void Adb::validate_token(const std::string&s,bool package){if(s.empty()||s.size()>200||!std::all_of(s.begin(),s.end(),[&](unsigned char c){return isalnum(c)||c=='_'||c=='-'||c=='.'||(!package&&(c==':'||c=='['||c==']'));}))throw Error("invalid_target","设备或应用标识无效");}
std::string Adb::command(const std::vector<std::string>&args,uint32_t timeout)const{
 check();cost("adb_host_processes");cost("adb_requests");auto began=host_now_ns();
 auto full=with_endpoint_args(args);
 try{
  auto r=run_process(exe_,full,timeout,4*1024*1024,[this]{return cancelled();});check();
  cost("adb_response_bytes",r.out.size()+r.err.size());cost("adb_duration_ns",host_now_ns()-began);
  if(r.timed_out)throw Error("adb_timeout","设备读取超时，请检查 USB 或 Wi-Fi 连接");
  if(r.exit_code!=0)throw Error("adb_failed",r.err.empty()?r.out:r.err);return r.out;
 }catch(...){cost("adb_errors");throw;}
}
ShellResult Adb::shell_detailed(const std::string&serial,const std::vector<std::string>&args,uint32_t timeout)const{
 validate_token(serial);check();check_endpoint();
 if(smart_socket_port_.has_value()){
  std::string cmd;
  for(size_t i=0;i<args.size();++i){if(i)cmd+=' ';cmd+=args[i];}
  cost("adb_smart_socket_requests");cost("adb_requests");auto began=host_now_ns();
  auto v2=adb_shell_v2(serial,cmd,timeout,*smart_socket_port_,[this]{return cancelled();},4*1024*1024,smart_socket_host_);
  check();
  if(!v2.fallback_allowed){
   cost("adb_response_bytes",v2.out.size()+v2.err.size());cost("adb_duration_ns",host_now_ns()-began);
   if(v2.timed_out){cost("adb_errors");throw Error("adb_timeout","设备读取超时，请检查 USB 或 Wi-Fi 连接");}
   if(!v2.error_code.empty()){cost("adb_errors");throw Error(v2.error_code,v2.error_message);}
   return {std::move(v2.out),std::move(v2.err),v2.exit_code,true};
  }
  cost("adb_shell_v2_fallbacks");
 }
 check();cost("adb_host_processes");cost("adb_requests");auto began=host_now_ns();
 std::vector<std::string> a{"-s",serial,"shell"};
 a.insert(a.end(),args.begin(),args.end());
 a=with_endpoint_args(std::move(a));
 try{
  auto r=run_process(exe_,a,timeout,4*1024*1024,[this]{return cancelled();});check();
  cost("adb_response_bytes",r.out.size()+r.err.size());cost("adb_duration_ns",host_now_ns()-began);
  if(r.timed_out)throw Error("adb_timeout","设备读取超时，请检查 USB 或 Wi-Fi 连接");
  return {std::move(r.out),std::move(r.err),r.exit_code,false};
 }catch(...){cost("adb_errors");throw;}
}
std::string Adb::shell(const std::string&serial,const std::vector<std::string>&args,uint32_t timeout)const{
 auto r=shell_detailed(serial,args,timeout);
 if(r.exit_code!=0){cost("adb_errors");throw Error("adb_failed",r.err.empty()?r.out:r.err);}
 return std::move(r.out);
}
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
 auto requested=host_now_ns();auto detailed=shell_detailed(serial,{"sh","-c",quoted},3000);if(detailed.exit_code!=0){cost("adb_errors");throw Error("adb_failed",detailed.err.empty()?detailed.out:detailed.err);}auto raw=std::move(detailed.out);auto received=host_now_ns();cost("target_checks");cost("device_source_reads",9);raw.erase(std::remove(raw.begin(),raw.end(),'\r'),raw.end());
 auto result=parse_target_watch(previous,frame_context_sections(raw,token,target_watch_sections),requested,received);result["watch_cost"]={{"adb_host_processes",detailed.used_smart_socket?0:1},{"adb_protocol_requests",1},{"device_source_read_commands",9},{"static_field_reads",0},{"application_version_period_ms",5000},{"watch_mode","full_package_v1"},{"response_bytes",dec(raw.size())}};return result;
}
json Adb::watch_target_light(const json&previous)const{
 auto serial=previous.at("serial").get<std::string>(),package=previous.at("package").get<std::string>(),token="PERFCAT_WATCH_"+unique_id();
 const std::string known_pid=previous.contains("pid")&&previous["pid"].is_string()?previous["pid"].get<std::string>():std::string{};
 auto script=target_watch_light_script(package,token,known_pid,previous.value("pinned_pid",""));std::string quoted="'";for(char c:script)quoted+=c=='\''?"'\\''":std::string(1,c);quoted+="'";
 auto requested=host_now_ns();auto detailed=shell_detailed(serial,{"sh","-c",quoted},2000);if(detailed.exit_code!=0){cost("adb_errors");throw Error("adb_failed",detailed.err.empty()?detailed.out:detailed.err);}auto raw=std::move(detailed.out);auto received=host_now_ns();cost("target_checks");cost("device_source_reads",6);raw.erase(std::remove(raw.begin(),raw.end(),'\r'),raw.end());
 auto result=parse_target_watch_light(previous,frame_context_sections(raw,token,target_watch_light_sections),requested,received);result["watch_cost"]={{"adb_host_processes",detailed.used_smart_socket?0:1},{"adb_protocol_requests",1},{"device_source_read_commands",6},{"static_field_reads",0},{"application_version_period_ms",30000},{"watch_mode","light_proc_v1"},{"response_bytes",dec(raw.size())}};return result;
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
 auto request=host_now_ns();auto detailed=shell_detailed(serial,{"sh","-c",quoted},5000);if(detailed.exit_code!=0){cost("adb_errors");throw Error("adb_failed",detailed.err.empty()?detailed.out:detailed.err);}auto raw=std::move(detailed.out);auto end=host_now_ns();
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
 identity["target_cost"]={{"adb_host_processes",detailed.used_smart_socket?1:2},{"adb_protocol_requests",2},{"static_field_reads",8},{"device_source_read_commands",reads},{"response_bytes",dec(raw.size())}};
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
static bool contains_exact_path(const std::string&text,const std::string&target){
 auto is_delim=[](char c){return c==' '||c=='\t'||c=='\''||c=='"'||c==';'||c=='&'||c=='|'||c=='('||c==')'||c=='<'||c=='>'||c=='=';};
 for(size_t pos=text.find(target);pos!=std::string::npos;pos=text.find(target,pos+1)){
  const bool left_ok=pos==0||is_delim(text[pos-1]);
  const bool right_ok=pos+target.size()==text.size()||is_delim(text[pos+target.size()]);
  if(left_ok&&right_ok)return true;
 }
 return false;
}
bool deployment_in_use(const std::string&process_listing,const std::string&deployment,const std::string&self_pid){
 const auto path="/data/local/tmp/perfcat/v1/"+deployment+"/perfcat-helper";
 std::istringstream processes(process_listing);std::string line;bool header=false;size_t rows=0;
 while(std::getline(processes,line)){
  std::istringstream args(line);std::string pid,executable;if(!(args>>pid))continue;
  if(pid=="PID"){header=true;continue;}
  if(!std::all_of(pid.begin(),pid.end(),[](unsigned char c){return std::isdigit(c);})||!(args>>executable))throw Error("cleanup_evidence","无法完整核实远端采集进程，保留运行目录");
  ++rows;
  if(!self_pid.empty()&&pid==self_pid)continue;
  const auto pid_end=line.find(pid)+pid.size();
  const auto rest=line.substr(pid_end);
  // Android ps may display only argv[0]'s basename. A shell running helper keeps
  // the full path token; a helper child proves ownership via exact --session.
  if(contains_exact_path(rest,path))return true;
  if(executable=="perfcat-helper"){
   std::string previous,word;while(args>>word){if(previous=="--session"&&word==deployment)return true;previous=std::move(word);}
  }
 }
 if(!header||rows==0)throw Error("cleanup_evidence","远端进程列表不完整，保留运行目录");
 return false;
}
CleanupOutcome Adb::cleanup_outcome(const std::string&serial,const std::string&deployment,bool expect_frametimeline,const std::string&expected_boot_id,const std::string&expected_hardware_serial)const{
 validate_token(serial);
 if(deployment.empty()||deployment.size()>160||!std::all_of(deployment.begin(),deployment.end(),[](unsigned char c){return std::isalnum(c)||c=='_'||c=='-';}))throw Error("invalid_deployment","清理任务身份无效");
 auto safe_id_val=[](const std::string&v){return v.size()<=160&&std::all_of(v.begin(),v.end(),[](unsigned char c){return std::isalnum(c)||c=='_'||c=='-'||c=='.'||c==':';});};
 if(!expected_boot_id.empty()&&!safe_id_val(expected_boot_id))throw Error("invalid_deployment","清理任务设备身份无效");
 if(!expected_hardware_serial.empty()&&!safe_id_val(expected_hardware_serial))throw Error("invalid_deployment","清理任务硬件序列号无效");
 const std::string base="/data/local/tmp/perfcat/";
 const std::string ftdir="/data/misc/perfetto-traces/";
 const std::string tok="PERFCAT_CLN_"+unique_id();
 // Single bounded request: verify device identity (boot_id / ro.serialno) BEFORE
 // ps inspection or deletion so a different phone reusing a Wi-Fi IP:port cannot
 // confirm cleanup via 'absent', then symmetric delimiter matching, self PID exclusion,
 // non-empty ps rows, symlink/ownership verification, and owned dir removal.
 // Legacy Wi-Fi cleanup retries without boot_id or hardware_serial cannot
 // prove device ownership because another phone may reuse the same IP:port.
 const bool is_wifi_serial=serial.find(':')!=std::string::npos||serial.find("._tcp")!=std::string::npos;
 if(is_wifi_serial&&expected_boot_id.empty()&&expected_hardware_serial.empty())return CleanupOutcome::unverified;
 std::string id_check;
 if(!expected_boot_id.empty()||!expected_hardware_serial.empty()){
  id_check="exp_boot='"+expected_boot_id+"'; exp_hw='"+expected_hardware_serial+"'; "
   "cur_boot=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null | tr -d '\\r\\n'); "
   "cur_hw=$(getprop ro.serialno 2>/dev/null | tr -d '\\r\\n'); "
   "id_ok=0; "
   "if [ -n \"$exp_boot\" ] && [ \"$cur_boot\" = \"$exp_boot\" ]; then id_ok=1; "
   "elif [ -n \"$exp_hw\" ] && [ \"$cur_hw\" = \"$exp_hw\" ]; then id_ok=1; fi; "
   "if [ \"$id_ok\" -eq 0 ]; then echo \"$tok:result:wrong_device\"; exit 0; fi; ";
 }
 const std::string script=
  "set -f; self=$$; dep="+deployment+"; base="+base+"; base_p=${base%/}; bn=perfcat-helper; "
  "v1=\"${base}v1\"; dir=\"$v1/$dep\"; helper=\"$dir/$bn\"; "
  "canonical=\"/data/local/tmp/perfcat\"\"/v1/$dep/$bn\"; "
  "ftdir="+ftdir+"; ftdir_p=${ftdir%/}; expect_ft="+(expect_frametimeline?"1":"0")+"; tok="+tok+"; "
  +id_check+
  "match_path(){ rem=\" $1\"; while :; do case \"$rem\" in *\"$2\"*) "
  "pre=${rem%%\"$2\"*}; suf=${rem#*\"$2\"}; "
  "case \"$pre\" in *' '|*'\t'|*\"'\"|*'\"'|*';'|*'&'|*'|'|*'('|*')'|*'<'|*'>'|*'=') "
  "case \"$suf\" in ''|' '*|'\t'*|\"'\"*|'\"'*|';'*|'&'*|'|'*|'('*|')'*|'<'*|'>'*|'='*) return 0;; esac;; esac; "
  "rem=\"r$suf\";; *) return 1;; esac; done; }; "
  "ps_out=$(ps -A -w -o PID,ARGS 2>/dev/null); ps_rc=$?; "
  "printf '%s:self_pid:%s\\n%s:ps_begin\\n%s\\n%s:ps_end:%d\\n' \"$tok\" \"$self\" \"$tok\" \"$ps_out\" \"$tok\" \"$ps_rc\"; "
  "if [ \"$ps_rc\" -ne 0 ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "printf '%s\\n' \"$ps_out\" | { "
  "hdr=0; rows=0; active=0; bad=0; "
  "while IFS= read -r line; do "
  "set -- $line; [ \"$#\" -eq 0 ] && continue; "
  "if [ \"$1\" = PID ]; then hdr=1; continue; fi; "
  "case \"$1\" in *[!0-9]*|'') bad=1; break;; esac; "
  "[ \"$#\" -ge 2 ] || { bad=1; break; }; "
  "rows=$((rows+1)); "
  "if [ \"$1\" = \"$self\" ]; then continue; fi; "
  "if match_path \"$line\" \"$helper\" || match_path \"$line\" \"$canonical\"; then active=1; break; fi; "
  "if [ \"$2\" = \"$bn\" ]; then prev=''; shift 2; for w in \"$@\"; do if [ \"$prev\" = '--session' ] && [ \"$w\" = \"$dep\" ]; then active=1; break 2; fi; prev=$w; done; fi; "
  "done; "
  "if [ \"$bad\" -ne 0 ] || [ \"$hdr\" -eq 0 ] || [ \"$rows\" -eq 0 ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "if [ \"$active\" -ne 0 ]; then echo \"$tok:result:in_use\"; exit 0; fi; "
  "if [ -L \"$base_p\" ] || [ -L \"$v1\" ] || [ -L \"$dir\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "dir_present=0; dir_has_ft=''; "
  "if [ -e \"$v1\" ]; then "
  "if [ ! -d \"$v1\" ] || [ ! -r \"$v1\" ] || [ ! -x \"$v1\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "if [ -e \"$dir\" ]; then "
  "if [ ! -d \"$dir\" ] || [ ! -r \"$dir\" ] || [ ! -x \"$dir\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "dir_present=1; "
  "ft_sym=''; set +f; for st in \"$dir\"/ft_*.stat \"$dir\"/ft_*.err; do if [ -L \"$st\" ]; then ft_sym=yes; break; fi; if [ -e \"$st\" ]; then dir_has_ft=yes; fi; done; set -f; "
  "if [ -n \"$ft_sym\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "fi; "
  "elif [ -e \"$base_p\" ]; then "
  "if [ ! -d \"$base_p\" ] || [ ! -r \"$base_p\" ] || [ ! -x \"$base_p\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "else "
  "case \"$base_p\" in */*) pdir=${base_p%/*};; *) pdir=.;; esac; if [ ! -d \"$pdir\" ] || [ ! -r \"$pdir\" ] || [ ! -x \"$pdir\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "fi; "
  "ext_has_ft=''; "
  "if [ -e \"$ftdir_p\" ] || [ -L \"$ftdir_p\" ]; then "
  "if [ -L \"$ftdir_p\" ] || [ ! -d \"$ftdir_p\" ] || [ ! -r \"$ftdir_p\" ] || [ ! -x \"$ftdir_p\" ]; then "
  "if [ \"$expect_ft\" -ne 0 ] || [ -n \"$dir_has_ft\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "else "
  "pf_sym=''; set +f; for pf in \"$ftdir\"perfcat_ft_\"$dep\"_ft_*.pftrace; do if [ -L \"$pf\" ]; then pf_sym=yes; break; fi; if [ -e \"$pf\" ]; then ext_has_ft=yes; fi; done; set -f; "
  "if [ -n \"$pf_sym\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "fi; "
  "fi; "
  "if [ -n \"$dir_has_ft\" ] || [ -n \"$ext_has_ft\" ]; then echo \"$tok:result:needs_frametimeline\"; exit 0; fi; "
  "if [ \"$dir_present\" -eq 0 ]; then echo \"$tok:result:absent\"; exit 0; fi; "
  "if [ -L \"$helper\" ]; then echo \"$tok:result:unverified\"; exit 0; fi; "
  "if rm -f \"$helper\" && rmdir \"$dir\"; then echo \"$tok:result:removed\"; else echo \"$tok:result:unverified\"; fi; "
  "}";
 auto run_once=[&]()->std::pair<CleanupOutcome,bool>{
  std::string out;
  try{out=shell(serial,{script},2000);}catch(const std::exception&){return {CleanupOutcome::unverified,false};}
  out.erase(std::remove(out.begin(),out.end(),'\r'),out.end());
  if(out.find(tok+":result:wrong_device")!=std::string::npos)return {CleanupOutcome::unverified,false};
  const auto smark=tok+":self_pid:",bmark=tok+":ps_begin\n",emark="\n"+tok+":ps_end:";
  const auto spos=out.find(smark);
  const auto bpos=out.find(bmark),epos=bpos==std::string::npos?std::string::npos:out.find(emark,bpos+bmark.size());
  if(spos==std::string::npos||bpos==std::string::npos||epos==std::string::npos||spos>=bpos)return {CleanupOutcome::unverified,false};
  const auto self_pid=trim(out.substr(spos+smark.size(),bpos-(spos+smark.size())));
  if(self_pid.empty()||!std::all_of(self_pid.begin(),self_pid.end(),[](unsigned char c){return std::isdigit(c);}))return {CleanupOutcome::unverified,false};
  const auto ps_text=out.substr(bpos+bmark.size(),epos-(bpos+bmark.size()));
  try{if(deployment_in_use(ps_text,deployment,self_pid))return {CleanupOutcome::in_use,false};}
  catch(const std::exception&){return {CleanupOutcome::unverified,false};}
  const auto rmark=tok+":result:";
  const auto rpos=out.rfind(rmark);
  if(rpos==std::string::npos)return {CleanupOutcome::unverified,false};
  auto val=trim(out.substr(rpos+rmark.size()));
  if(auto nl=val.find('\n');nl!=std::string::npos)val.resize(nl);
  if(val=="absent")return {CleanupOutcome::absent,false};
  if(val=="removed")return {CleanupOutcome::removed,false};
  if(val=="in_use")return {CleanupOutcome::in_use,false};
  if(val=="needs_frametimeline")return {CleanupOutcome::unverified,true};
  return {CleanupOutcome::unverified,false};
 };
 auto [outcome,needs_ft]=run_once();
 if(needs_ft){
  try{
   if(!cleanup_frametimeline(*this,serial,deployment))return CleanupOutcome::in_use;
  }catch(const std::exception&){
   return CleanupOutcome::unverified;
  }
  auto [second,still_ft]=run_once();
  return still_ft?CleanupOutcome::unverified:second;
 }
 return outcome;
}
void Adb::cleanup(const std::string&serial,const std::string&session,bool expect_frametimeline,const std::string&expected_boot_id,const std::string&expected_hardware_serial)const{
 auto outcome=cleanup_outcome(serial,session,expect_frametimeline,expected_boot_id,expected_hardware_serial);
 if(outcome!=CleanupOutcome::absent&&outcome!=CleanupOutcome::removed)throw Error("cleanup_unverified","远端运行目录清理未确认");
}
CleanupOutcome Adb::cleanup_if_inactive_outcome(const std::string&serial,const std::string&deployment,bool expect_frametimeline,const std::string&expected_boot_id,const std::string&expected_hardware_serial)const{
 return cleanup_outcome(serial,deployment,expect_frametimeline,expected_boot_id,expected_hardware_serial);
}
bool Adb::cleanup_if_inactive(const std::string&serial,const std::string&deployment,bool expect_frametimeline,const std::string&expected_boot_id,const std::string&expected_hardware_serial)const{
 auto outcome=cleanup_outcome(serial,deployment,expect_frametimeline,expected_boot_id,expected_hardware_serial);
 return outcome==CleanupOutcome::absent||outcome==CleanupOutcome::removed;
}
}
