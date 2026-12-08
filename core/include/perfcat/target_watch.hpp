#pragma once
#include "adb.hpp"
#include "observations.hpp"
#include "perfcat/helper.hpp"
namespace perfcat {
inline const std::vector<std::string> target_watch_sections={"boot_before","package","pid","stat_before","status","cmdline","stat_after","boot_after"};
inline std::string target_watch_script(const std::string&package,const std::string&token,const std::string& pinned={}){
 Adb::validate_token(package,true);Adb::validate_token(token);
 std::string script="perfcat_watch_pid=$(pidof "+package+" 2>/dev/null); case \"$perfcat_watch_pid\" in *[!0-9]*|'') perfcat_watch_path=/proc/perfcat-no-unique-process ;; *) perfcat_watch_path=/proc/$perfcat_watch_pid ;; esac; ";
 if(!pinned.empty()){
  if(!std::regex_match(pinned,std::regex("[1-9][0-9]{0,9}")))throw Error("pid_invalid","PID 无效");
  script+="case \" $perfcat_watch_pid \" in *' "+pinned+" '*) perfcat_watch_pid="+pinned+"; perfcat_watch_path=/proc/"+pinned+" ;; *) perfcat_watch_pid=''; perfcat_watch_path=/proc/perfcat-no-process ;; esac; ";
 }
 std::vector<std::string> commands={"cat /proc/sys/kernel/random/boot_id","dumpsys package "+package,"printf '%s\\n' \"$perfcat_watch_pid\"","cat $perfcat_watch_path/stat","cat $perfcat_watch_path/status","cat $perfcat_watch_path/cmdline","cat $perfcat_watch_path/stat","cat /proc/sys/kernel/random/boot_id"};
 for(size_t i=0;i<commands.size();++i){auto name=target_watch_sections[i];script+="echo "+token+":"+name+"; "+commands[i]+" 2>&1; perfcat_watch_status=$?; echo; echo "+token+":end:"+name+":$perfcat_watch_status; ";}return script;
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
}
