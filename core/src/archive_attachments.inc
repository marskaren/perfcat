auto attachment_names=archive_attachment_names(record);
if(!attachment_names.empty()){
 for(auto&name:attachment_names){check();auto relative=from_utf8(name);auto destination=work/relative;archive_path_key(name,work);fs::create_directories(destination.parent_path());
  if(name=="attachments/manifest.json")export_write_json(destination,record.at("attachment_manifest"));
  else{auto file=source.parent_path()/relative;archive_check_local_path(file);auto local=name.substr(12);auto found=std::find_if(record["attachment_manifest"]["files"].begin(),record["attachment_manifest"]["files"].end(),[&](auto&f){return f.at("path")==local;});must(found!=record["attachment_manifest"]["files"].end()&&hash_file(file,check)==found->at("sha256").template get<std::string>()&&fs::file_size(file)==number(*found,"bytes"),"attachment_checksum","冻结附件校验失败");fs::copy_file(file,destination);export_sync_file(destination);must(hash_file(destination,check)==found->at("sha256").template get<std::string>()&&fs::file_size(destination)==number(*found,"bytes"),"attachment_checksum","归档附件副本与冻结清单不一致");}
  metadata_names.push_back(name);
 }
}
