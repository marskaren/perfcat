#include "perfcat/protocol.hpp"
#include "perfcat_protocol_commands.hpp"
#include <algorithm>
#include <random>
#include <regex>
#include <set>
#include <ctime>
#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#endif
namespace perfcat {
std::string utc_timestamp(){auto time=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());std::tm utc{};
#ifdef _WIN32
 gmtime_s(&utc,&time);
#else
 gmtime_r(&time,&utc);
#endif
 std::array<char,32>text{};std::strftime(text.data(),text.size(),"%Y-%m-%dT%H:%M:%SZ",&utc);return text.data();}
uint64_t host_now_ns() {
#ifdef _WIN32
  return GetTickCount64()*1000000ULL;
#else
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
std::string unique_id(){ std::array<unsigned char,16>b{};
#ifdef _WIN32
  if(BCryptGenRandom(nullptr,b.data(),static_cast<ULONG>(b.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0) throw Error("random_failed","无法生成安全任务标识");
#else
  std::random_device rd; for(auto& x:b)x=static_cast<unsigned char>(rd());
#endif
  const char*h="0123456789abcdef";std::string r;for(auto x:b){r+=h[x>>4];r+=h[x&15];}return r;
}
std::string utf8_path(const fs::path& p){auto s=p.u8string();return std::string(s.begin(),s.end());}
fs::path from_utf8(const std::string& p){return fs::u8path(p);}
fs::path module_path(){
#ifdef _WIN32
 std::wstring path(32768,0);auto length=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));if(!length||length>=path.size())throw Error("module_path","无法确定组件目录");path.resize(length);return fs::path(path);
#else
 std::array<char,4096>path{};auto n=readlink("/proc/self/exe",path.data(),path.size());if(n<=0)throw Error("module_path","无法确定组件目录");return fs::path(std::string(path.data(),n));
#endif
}
bool read_message(std::istream& in,json& msg){unsigned char b[4];in.read(reinterpret_cast<char*>(b),4);if(in.gcount()==0&&in.eof())return false;if(in.gcount()!=4)throw Error("truncated_header","协议长度头不完整");uint32_t n=b[0]|uint32_t(b[1])<<8|uint32_t(b[2])<<16|uint32_t(b[3])<<24;if(n==0||n>max_control_bytes)throw Error("message_too_large","协议消息长度超限");std::string body(n,'\0');in.read(body.data(),n);if(in.gcount()!=n)throw Error("truncated_payload","协议消息内容不完整");msg=json::parse(body);return true;}
void write_message(std::ostream& out,const json& msg){auto body=msg.dump();if(body.empty()||body.size()>max_control_bytes){if(msg.value("type","")=="response")body=json{{"type","response"},{"protocol_version",1},{"core_instance_id",msg.value("core_instance_id","")},{"command_id",msg.value("command_id","")},{"ok",false},{"error",{{"code","message_too_large"},{"message","查询结果超出消息预算，请缩小区间或使用数据包导出"}}}}.dump();else throw Error("message_too_large","状态消息超过协议预算");}uint32_t n=static_cast<uint32_t>(body.size());char b[4]={char(n),char(n>>8),char(n>>16),char(n>>24)};out.write(b,4);out.write(body.data(),body.size());out.flush();if(!out)throw Error("pipe_closed","宿主连接已关闭");}
static bool decimal(const json& j){if(!j.is_string())return false;auto s=j.get<std::string>();return !s.empty()&&s.size()<=20&&(s.size()==1||s[0]!='0')&&std::all_of(s.begin(),s.end(),[](unsigned char c){return c>='0'&&c<='9';});}
static size_t unicode_length(const std::string&text){return std::count_if(text.begin(),text.end(),[](unsigned char c){return (c&0xc0)!=0x80;});}
void validate_command(const json& c){
  if(!c.is_object()||c.value("type","")!="command"||!c.contains("protocol_version")||c["protocol_version"]!=1)throw Error("protocol_mismatch","组件协议不兼容，请修复安装");
  for(auto k:{"core_instance_id","command_id","name"})if(!c.contains(k)||!c[k].is_string()||c[k].get<std::string>().empty()||unicode_length(c[k].get<std::string>())>128)throw Error("invalid_command","命令标识无效");
  if(!c.contains("session_id")||(!c["session_id"].is_null()&&!c["session_id"].is_string())||!c.contains("payload")||!c["payload"].is_object())throw Error("invalid_command","命令字段无效");
  if(c["session_id"].is_string()&&unicode_length(c["session_id"].get<std::string>())>128)throw Error("invalid_command","会话标识超过128字符");
  static const std::set<std::string>fields={"type","protocol_version","core_instance_id","command_id","session_id","expected_control_revision","target_generation","name","payload","start_operation_id"};
  for(auto it=c.begin();it!=c.end();++it)if(!fields.contains(it.key()))throw Error("invalid_command","命令包含协议未声明字段: "+it.key());
  if(c.contains("start_operation_id")&&(!c["start_operation_id"].is_string()||c["start_operation_id"].get<std::string>().empty()||unicode_length(c["start_operation_id"].get<std::string>())>128))throw Error("invalid_operation","启动操作标识格式无效");
  auto name=c.at("name").get<std::string>();if(std::find(std::begin(protocol_command_names),std::end(protocol_command_names),name)==std::end(protocol_command_names))throw Error("unknown_command","命令不在当前协议schema中");
  for(auto k:{"expected_control_revision","target_generation"})if(!c.contains(k)||!decimal(c[k]))throw Error("invalid_revision","命令版本必须为十进制字符串");
  auto n=c["name"].get<std::string>();if(n=="start"||n=="cancel_start")if(!c.contains("start_operation_id"))throw Error("invalid_operation","缺少启动操作标识");
  const auto&payload=c.at("payload");
  if(name=="start"&&payload.contains("sample_period_ms")){const auto& period=payload.at("sample_period_ms");if(!period.is_number_integer()||(period!=500&&period!=1000&&period!=2000))throw Error("invalid_period","资源采样周期必须为 500、1000 或 2000 ms");}
  if(name=="select_target"&&payload.contains("pid")&&(!payload["pid"].is_string()||!std::regex_match(payload["pid"].get<std::string>(),std::regex("[1-9][0-9]{0,9}"))))throw Error("pid_invalid","PID 无效");
  if(name=="list_apps"&&payload.contains("include_system")&&!payload["include_system"].is_boolean())throw Error("invalid_command","include_system 必须为布尔值");
  if(name=="set_save_directory"&&payload.contains("reset_default")&&!payload["reset_default"].is_boolean())throw Error("invalid_command","reset_default 必须为布尔值");
  if(payload.contains("selection")&&payload.contains("interval"))throw Error("selection_interval_conflict","selection 与 interval 不能同时指定");
  for(const auto*side:{"a","b"})if(payload.contains(std::string("selection_")+side)&&payload.contains(std::string("interval_")+side))throw Error("selection_interval_conflict","比较同侧的 selection 与 interval 不能同时指定");
}
}
