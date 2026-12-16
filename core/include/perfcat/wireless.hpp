#pragma once
#include "common.hpp"
#include <regex>
#include <sstream>
namespace perfcat {
inline std::string wireless_endpoint(const std::string& text) {
 if(text.empty()||text.size()>253)throw Error("invalid_endpoint","请输入手机显示的地址和端口");
 auto colon=text.rfind(':');if(colon==std::string::npos)throw Error("invalid_endpoint","地址必须包含端口；IPv6 使用 [地址]:端口");
 auto host=text.substr(0,colon),port=text.substr(colon+1);
 if(port.empty()||port.size()>5||!std::all_of(port.begin(),port.end(),[](char c){return c>='0'&&c<='9';}))throw Error("invalid_endpoint","端口必须为 1–65535");
 auto p=std::stoul(port);if(!p||p>65535)throw Error("invalid_endpoint","端口必须为 1–65535");
 bool valid=false;
 if(host.starts_with('[')&&host.ends_with(']')) {
  auto ip=host.substr(1,host.size()-2);valid=ip.find(':')!=std::string::npos&&std::regex_match(ip,std::regex("[0-9A-Fa-f:.]+"));
 }else valid=std::regex_match(host,std::regex("[A-Za-z0-9](?:[A-Za-z0-9.-]*[A-Za-z0-9])?"));
 if(!valid||host.find("..")!=std::string::npos)throw Error("invalid_endpoint","地址格式无效，不接受命令或路径");
 return host+":"+std::to_string(p);
}
inline json wireless_services(const std::string& text) {
 json services=json::array();std::istringstream lines(text);std::string line;
 while(std::getline(lines,line)){std::istringstream fields(line);std::string name,type,endpoint;fields>>name>>type>>endpoint;
  if(type!="_adb-tls-connect._tcp"&&type!="_adb-tls-pairing._tcp"&&type!="_adb._tcp")continue;
  try{endpoint=wireless_endpoint(endpoint);}catch(const Error&){continue;}
  if(services.size()>=64)break;services.push_back({{"name",name},{"service",type},{"endpoint",endpoint},{"pairing",type=="_adb-tls-pairing._tcp"}});
 }return {{"services",services},{"manual_available",true}};
}
inline bool same_device(const json&a,const json&b){
 const auto boot=a.value("boot_id",""),hardware=a.value("hardware_serial","");
 return !boot.empty()&&!hardware.empty()&&hardware!="unknown"&&boot==b.value("boot_id","")&&hardware==b.value("hardware_serial","");
}
class Adb;
std::string usb_wifi_endpoint(const std::string& output);
json discover_wireless_devices(const Adb& adb);
json connect_wireless_device(const Adb& adb,const json& payload);
}
