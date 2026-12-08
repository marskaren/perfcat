#pragma once
#include "perfcat/archive_jobs.hpp"
namespace perfcat {
inline std::string report_attachment_path(const std::string& path,const std::string& side){
 if(side.empty())return path;auto split=path.find('/');
 return split==std::string::npos?side+"/"+path:path.substr(0,split+1)+side+"/"+path.substr(split+1);
}
inline void freeze_single_report_attachments(json&r,const json&p,const std::string&side){
 auto log_mode=p.value("include_device_logs","full");if(log_mode!="none"&&log_mode!="selection"&&log_mode!="full")throw Error("attachment_export","日志导出选项无效");
 r["_report_attachment_files"]=json::array();r["_report_log_mode"]=log_mode;auto names=archive_attachment_names(r);if(names.empty()){if(log_mode=="selection")r["_report_log_mode"]="none";return;}
 bool has_logs=false;for(const auto&f:r["attachment_manifest"]["files"])if(f.value("kind","")=="device_log"&&number(f,"bytes")>0)has_logs=true;
 if(log_mode=="selection"&&!has_logs)r["_report_log_mode"]="none";
 auto range=r.value("_report_interval",json(nullptr));auto origin=number(r,"actual_start_host_ns"),lo=origin,hi=number(r,"end_host_ns");if(range.is_object()){lo+=static_cast<uint64_t>(range.at("from_ms").get<double>()*1e6);hi=origin+static_cast<uint64_t>(range.at("to_ms").get<double>()*1e6);}
 for(auto f:r["attachment_manifest"]["files"]){auto kind=f.value("kind","");bool shot=kind=="screenshot"&&p.value("include_screenshots",true)&&number(f,"capture_end_host_ns")>=lo&&number(f,"capture_start_host_ns")<hi;bool log=kind=="device_log"&&log_mode=="full";if(!shot&&!log)continue;f["source_relative_path"]="attachments/"+f.at("path").get<std::string>();f["path"]=report_attachment_path(f.at("path"),side);if(!side.empty())f["record_side"]=side;r["_report_attachment_files"].push_back(f);}
 if(log_mode=="selection"&&has_logs)r["_report_attachment_files"].push_back({{"kind","log_excerpt"},{"path",report_attachment_path("logs/selected.txt",side)},{"record_side",side}});
}
inline void freeze_report_attachments(json&r,const json&p){
 const bool comparison=r.contains("_comparison");freeze_single_report_attachments(r,p,comparison?"B":"");
 if(comparison){auto&a=r["_comparison"]["a_record"];freeze_single_report_attachments(a,p,"A");for(auto&f:a["_report_attachment_files"])r["_report_attachment_files"].push_back(f);}
}
}
