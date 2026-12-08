#pragma once
#include "adb.hpp"
#include <functional>
namespace perfcat {
// Public record projections keep the frozen manifest on disk for exports.
inline void project_attachment_manifest(json& record){
 if(!record.is_object()||!record.contains("attachment_manifest"))return;
 auto& manifest=record.at("attachment_manifest");
 if(manifest.is_object()&&manifest.contains("files")){
  manifest["file_count"]=manifest.at("files").size();
  manifest.erase("files");
  if(manifest.contains("events"))manifest["event_count"]=manifest.at("events").size();
  manifest.erase("events");
 }
}
json attachment_config(const json&payload);
class AttachmentRun {
 struct Impl;std::unique_ptr<Impl>impl_;
public:
 AttachmentRun(Adb adb,json target,fs::path directory,json config,std::function<void(json)>event);
 ~AttachmentRun();
 void request_screenshot();void rebind(json target);void stop();bool finished()const;
 json snapshot()const;
};
json list_attachments(const fs::path&directory,const json&request);
json query_device_logs(const fs::path&directory,const json&request,uint64_t origin);
json resolve_attachment(const fs::path&directory,const std::string&id);
}
