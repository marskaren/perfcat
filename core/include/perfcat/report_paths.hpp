#pragma once
#include "common.hpp"
#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace perfcat {
// A bounded UTF-8 label with no Windows path syntax or reserved device stem.
inline std::string report_label(std::string value) {
 for(auto& c:value)if(static_cast<unsigned char>(c)<32||std::string("<>:\"/\\|?*").find(c)!=std::string::npos)c='_';
 auto first=value.find_first_not_of(" .");value=first==std::string::npos?std::string{}:value.substr(first);
 auto stem=value.substr(0,value.find('.'));while(!stem.empty()&&stem.back()==' ')stem.pop_back();
 for(auto&c:stem)if(c>='a'&&c<='z')c=static_cast<char>(c-'a'+'A');
 bool reserved=stem=="CON"||stem=="PRN"||stem=="AUX"||stem=="NUL"||stem=="CLOCK$"||stem=="CONIN$"||stem=="CONOUT$";
 if(stem.starts_with("COM")||stem.starts_with("LPT")){auto suffix=stem.substr(3);reserved|=(suffix.size()==1&&suffix[0]>='0'&&suffix[0]<='9')||suffix=="¹"||suffix=="²"||suffix=="³";}
 if(reserved)value="report_"+value;
 auto end=std::min<size_t>(value.size(),48);
 while(end<value.size()&&end>0&&(static_cast<unsigned char>(value[end])&0xc0)==0x80)--end;
 value.resize(end);
 while(!value.empty()&&(value.back()=='.'||value.back()==' '))value.pop_back();
 return value.empty()?"性能测试":value;
}
inline std::string report_folder_name(const json& record,const std::string& id) {
 auto now=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());std::tm local{};
#ifdef _WIN32
 localtime_s(&local,&now);
#else
 localtime_r(&now,&local);
#endif
 std::ostringstream stamp;stamp<<std::put_time(&local,"%Y%m%d_%H%M%S");
 auto name=report_label(record.value("name","性能测试"));
 if(record.contains("_comparison"))name+="_对比";
 return name+"_"+stamp.str()+"_"+id;
}
inline fs::path report_output_path(const fs::path& root,const json& payload,const char* key) {
 if(!payload.contains(key)||payload.at(key)=="")return root;
 auto path=from_utf8(payload.at(key).get<std::string>());
 return (path.is_absolute()?path:root/path).lexically_normal();
}
}
