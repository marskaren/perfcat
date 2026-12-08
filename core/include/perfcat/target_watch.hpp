#pragma once
#include "adb.hpp"
#include "observations.hpp"
#include "perfcat/helper.hpp"
namespace perfcat {
inline const std::vector<std::string> target_watch_sections={"boot_before","package","pid","stat_before","status","cmdline","stat_after","boot_after"};
inline const std::vector<std::string> target_watch_light_sections={"boot_before","pid","stat_before","status","cmdline","stat_after","boot_after"};
inline std::string target_watch_light_script(const std::string&package,const std::string&token,const std::string&known_pid={},const std::string&pinned={}){
 Adb::validate_token(package,true);Adb::validate_token(token);
 if(!known_pid.empty()&&!std::regex_match(known_pid,std::regex("[1-9][0-9]{0,9}")))throw Error("pid_invalid","PID 无效");
 if(!pinned.empty()&&!std::regex_match(pinned,std::regex("[1-9][0-9]{0,9}")))throw Error("pid_invalid","PID 无效");
 // Lightweight steady-state identity watch: preserves strict boot_before/boot_after
 // bracketing and full /proc/<pid> stat/status/cmdline verification without invoking
 // dumpsys package or scanning all of /proc via pidof while the known PID is alive.
 std::string script="b0=''; echo "+token+":boot_before; if IFS= read -r b0 < /proc/sys/kernel/random/boot_id 2>&1 || [ -n \"$b0\" ]; then printf '%s\\n' \"$b0\"; rc=0; else rc=1; fi; echo; echo "+token+":end:boot_before:$rc; ";
 const std::string probe_pid=!pinned.empty()?pinned:known_pid;
 if(!probe_pid.empty()){
  script+="if [ -r /proc/"+probe_pid+"/stat ] && [ -r /proc/"+probe_pid+"/status ] && [ -r /proc/"+probe_pid+"/cmdline ]; then perfcat_watch_pid="+probe_pid+"; perfcat_watch_path=/proc/"+probe_pid+"; else perfcat_watch_pid=''; perfcat_watch_path=/proc/perfcat-no-process; fi; ";
 }else{
  script+="perfcat_watch_pid=$(pidof "+package+" 2>/dev/null); case \"$perfcat_watch_pid\" in *[!0-9]*|'') perfcat_watch_path=/proc/perfcat-no-unique-process ;; *) perfcat_watch_path=/proc/$perfcat_watch_pid ;; esac; ";
 }
 script+="echo "+token+":pid; printf '%s\\n' \"$perfcat_watch_pid\"; echo; echo "+token+":end:pid:0; ";
 script+="s0=''; echo "+token+":stat_before; if [ -r \"$perfcat_watch_path/stat\" ] && { IFS= read -r s0 < \"$perfcat_watch_path/stat\" 2>&1 || [ -n \"$s0\" ]; }; then printf '%s\\n' \"$s0\"; rc=0; else rc=1; fi; echo; echo "+token+":end:stat_before:$rc; ";
 script+="echo "+token+":status; cat $perfcat_watch_path/status 2>&1; rc=$?; echo; echo "+token+":end:status:$rc; ";
 script+="echo "+token+":cmdline; cat $perfcat_watch_path/cmdline 2>&1; rc=$?; echo; echo "+token+":end:cmdline:$rc; ";
 script+="s1=''; echo "+token+":stat_after; if [ -r \"$perfcat_watch_path/stat\" ] && { IFS= read -r s1 < \"$perfcat_watch_path/stat\" 2>&1 || [ -n \"$s1\" ]; }; then printf '%s\\n' \"$s1\"; rc=0; else rc=1; fi; echo; echo "+token+":end:stat_after:$rc; ";
 script+="b1=''; echo "+token+":boot_after; if IFS= read -r b1 < /proc/sys/kernel/random/boot_id 2>&1 || [ -n \"$b1\" ]; then printf '%s\\n' \"$b1\"; rc=0; else rc=1; fi; echo; echo "+token+":end:boot_after:$rc; ";
 return script;
}
inline std::string target_watch_script(const std::string&package,const std::string&token,const std::string& pinned={}){
 Adb::validate_token(package,true);Adb::validate_token(token);
 if(!pinned.empty()&&!std::regex_match(pinned,std::regex("[1-9][0-9]{0,9}")))throw Error("pid_invalid","PID 无效");
 // Strict boot_id bracketing: boot_before finishes first, then dumpsys package
 // and /proc reads execute concurrently over a pipe (zero temp files, zero
 // stdout interleaving), and boot_after runs strictly after both finish.
 std::string script="echo "+token+":boot_before; cat /proc/sys/kernel/random/boot_id 2>&1; perfcat_watch_status=$?; echo; echo "+token+":end:boot_before:$perfcat_watch_status; ";
 script+="(dumpsys package "+package+" 2>&1; printf '\\n%s:end:package:%d\\n' "+token+" \"$?\") | { ";
 script+="perfcat_watch_pid=$(pidof "+package+" 2>/dev/null); case \"$perfcat_watch_pid\" in *[!0-9]*|'') perfcat_watch_path=/proc/perfcat-no-unique-process ;; *) perfcat_watch_path=/proc/$perfcat_watch_pid ;; esac; ";
 if(!pinned.empty()){
  script+="case \" $perfcat_watch_pid \" in *' "+pinned+" '*) perfcat_watch_pid="+pinned+"; perfcat_watch_path=/proc/"+pinned+" ;; *) perfcat_watch_pid=''; perfcat_watch_path=/proc/perfcat-no-process ;; esac; ";
 }
 const std::vector<std::pair<std::string,std::string>> proc_cmds={
  {"pid","printf '%s\\n' \"$perfcat_watch_pid\""},
  {"stat_before","cat $perfcat_watch_path/stat"},
  {"status","cat $perfcat_watch_path/status"},
  {"cmdline","cat $perfcat_watch_path/cmdline"},
  {"stat_after","cat $perfcat_watch_path/stat"}
 };
 for(const auto&[name,cmd]:proc_cmds){
  script+="echo "+token+":"+name+"; "+cmd+" 2>&1; perfcat_watch_status=$?; echo; echo "+token+":end:"+name+":$perfcat_watch_status; ";
 }
 script+="echo "+token+":package; cat; }; ";
 script+="echo "+token+":boot_after; cat /proc/sys/kernel/random/boot_id 2>&1; perfcat_watch_status=$?; echo; echo "+token+":end:boot_after:$perfcat_watch_status; ";
 return script;
}
inline std::string target_inspect_script(const std::string& package,const std::string& token){
 Adb::validate_token(package,true);Adb::validate_token(token);
 std::string script="token="+token+"; package="+package+"; ";
 script+=R"SH(
section(){ name=$1; shift; echo "$token:$name"; "$@" 2>&1; rc=$?; echo; echo "$token:end:$name:$rc"; }
section boot_before cat /proc/sys/kernel/random/boot_id
section package dumpsys package "$package"
section hardware_serial getprop ro.serialno
section build_fingerprint getprop ro.build.fingerprint
section sdk getprop ro.build.version.sdk
section abi_list getprop ro.product.cpu.abilist
section model getprop ro.product.model
section android_version getprop ro.build.version.release
section abi getprop ro.product.cpu.abi
section page_size getconf PAGE_SIZE
pids=$(pidof "$package" 2>/dev/null); section pid echo "$pids"
for pid in $pids; do
 case "$pid" in *[!0-9]*) exit 2;; esac
 section stat_before_$pid cat /proc/$pid/stat
 section status_$pid cat /proc/$pid/status
 section cmdline_$pid cat /proc/$pid/cmdline
 section stat_after_$pid cat /proc/$pid/stat
 if [ ! -d "/proc/$pid" ]; then section gone_$pid echo gone; fi
done
section boot_after cat /proc/sys/kernel/random/boot_id
)SH";return script;
}
inline json parse_target_watch(const json&previous,const std::map<std::string,std::string>&parts,uint64_t requested,uint64_t received){
 auto text=[&](const std::string&key){auto it=parts.find(key);if(it==parts.end())throw Error("target_evidence","Incomplete target identity evidence");return it->second;};
 auto trim=[](std::string s){while(!s.empty()&&std::isspace(static_cast<unsigned char>(s.back())))s.pop_back();return s;};
 auto boot=trim(text("boot_before"));if(boot.empty()||boot!=trim(text("boot_after")))throw Error("target_evidence","Device boot changed during target verification");
 json result=previous;result["boot_id"]=boot;result["process_alive"]=false;result["pid"]=nullptr;result["process_start_ticks"]=nullptr;result.erase("uid");result.erase("user_id");
 result["observed_host_ns"]=dec(received);result["identity_evidence"]={{"requested_host_ns",dec(requested)},{"received_host_ns",dec(received)},{"boot_id",boot},{"kind","pid_start_uid_cmdline_bracket_v1"}};
 if(boot!=previous.value("boot_id","")){for(auto key:{"sdk","abi_list","page_size","model","android_version","abi"})result.erase(key);return result;}
 auto package=text("package");std::smatch match;auto extract=[&](const std::string&pattern){return std::regex_search(package,match,std::regex(pattern))?match[1].str():"";};
 if(parts.contains("package:error"))throw Error("target_package","Application version verification failed");
 result["version_code"]=extract(R"(versionCode=([0-9]+))");result["version_name"]=extract(R"(versionName=([^\r\n ]+))");
 if(result["version_code"]=="")return result;
 auto pid=unique_main_pid(text("pid"));if(pid.empty())return result;
 auto before=helper::parse_proc_stat(text("stat_before")),after=helper::parse_proc_stat(text("stat_after"));auto cmd=text("cmdline");
 if(!before||!after||before->pid!=std::stoul(pid)||after->pid!=before->pid||before->start_ticks!=after->start_ticks||cmd.substr(0,cmd.find('\0'))!=previous.at("package").get<std::string>())throw Error("process_identity","Process changed during target verification");
 auto uid=process_uid(text("status"));
 if(previous.contains("pinned_pid")&&(previous.value("uid",json(nullptr))!=dec(uid)||previous.value("process_start_ticks",json(nullptr))!=dec(before->start_ticks)))throw Error("process_identity","选定的进程实例已变化，请重新选择");
 result["uid"]=dec(uid);result["user_id"]=uid/100000;result["pid"]=pid;result["process_start_ticks"]=dec(before->start_ticks);result["process_alive"]=true;return result;
}
inline json parse_target_watch_light(const json&previous,const std::map<std::string,std::string>&parts,uint64_t requested,uint64_t received){
 auto text=[&](const std::string&key){auto it=parts.find(key);if(it==parts.end())throw Error("target_evidence","Incomplete target identity evidence");return it->second;};
 auto trim=[](std::string s){while(!s.empty()&&std::isspace(static_cast<unsigned char>(s.back())))s.pop_back();return s;};
 auto boot=trim(text("boot_before"));if(boot.empty()||boot!=trim(text("boot_after")))throw Error("target_evidence","Device boot changed during target verification");
 json result=previous;result["boot_id"]=boot;result["process_alive"]=false;result["pid"]=nullptr;result["process_start_ticks"]=nullptr;result.erase("uid");result.erase("user_id");
 result["observed_host_ns"]=dec(received);result["identity_evidence"]={{"requested_host_ns",dec(requested)},{"received_host_ns",dec(received)},{"boot_id",boot},{"kind","pid_start_uid_cmdline_bracket_v1"}};
 if(boot!=previous.value("boot_id","")){for(auto key:{"sdk","abi_list","page_size","model","android_version","abi"})result.erase(key);return result;}
 auto pid=unique_main_pid(text("pid"));if(pid.empty())return result;
 auto before=helper::parse_proc_stat(text("stat_before")),after=helper::parse_proc_stat(text("stat_after"));auto cmd=text("cmdline");
 if(!before||!after||before->pid!=std::stoul(pid)||after->pid!=before->pid||before->start_ticks!=after->start_ticks||cmd.substr(0,cmd.find('\0'))!=previous.at("package").get<std::string>())throw Error("process_identity","Process changed during target verification");
 auto uid=process_uid(text("status"));
 if(previous.contains("pinned_pid")&&(previous.value("uid",json(nullptr))!=dec(uid)||previous.value("process_start_ticks",json(nullptr))!=dec(before->start_ticks)))throw Error("process_identity","选定的进程实例已变化，请重新选择");
 result["uid"]=dec(uid);result["user_id"]=uid/100000;result["pid"]=pid;result["process_start_ticks"]=dec(before->start_ticks);result["process_alive"]=true;return result;
}
}
