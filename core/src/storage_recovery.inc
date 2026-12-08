#include "storage_rebuild.inc"
void Storage::release_failed_writer(json&r){
 r["persisted_watermark"]=watermark_;r["sample_count"]=number(watermark_,"sequence");
 if(active_){sqlite3_exec(active_,"ROLLBACK",nullptr,nullptr,nullptr);sqlite3_close_v2(active_);active_=nullptr;active_id_.clear();}
 r["lifecycle"]="ended";r["persistence"]="failed";r["recovery_required"]=true;r["writer_released"]=true;
 try{catalog_record(r);}catch(const std::exception&){}
}
bool Storage::has_pending_recovery(){
 Stmt q(catalog_,"SELECT 1 FROM records WHERE json_extract(json,'$.recovery_required')=1 LIMIT 1");return q.step()==SQLITE_ROW;
}
json Storage::preserve_recovery(const std::string&id){
 auto r=record(id);if(r.value("lifecycle","")!="ended")throw Error("record_active","请等待采集和保存结束");
 if(active_&&active_id_==id)throw Error("writer_busy","记录仍有活动写入者");
 r["recovery_required"]=false;r["recovery_preserved"]=true;catalog_record(r);return r;
}
json Storage::edit_scene(const std::string&id,const std::string&marker,const std::string&expected,const json&changes){
 auto r=record(id);if(r.value("lifecycle","")!="ended")throw Error("record_active","采集中请新建场景标记，结束后可修改标签");
 if(r.value("metadata_revision","1")!=expected)throw Error("metadata_changed","场景标签已变化，请重新读取");
 Db d(record_path(r)/"session.sqlite");Stmt q(d.p,"SELECT json FROM markers WHERE id=?1");q.bind(1,marker);if(q.step()!=SQLITE_ROW)throw Error("marker_missing","场景标记不存在");auto value=json::parse(q.str(0));
 if(r.contains("marker_overrides")&&r["marker_overrides"].contains(marker))value=r["marker_overrides"][marker];
 for(auto key:{"name","note"})if(changes.contains(key)){auto text=changes.at(key).get<std::string>();if(text.size()>(std::string(key)=="name"?1000:10000))throw Error("marker_limit","场景名称或备注过长");value[key]=text;}
 r["marker_overrides"][marker]=value;if(r["marker_overrides"].dump().size()>128*1024)throw Error("marker_metadata_limit","场景标签修订超过128KiB预算，请缩短备注");
 r["metadata_revision"]=dec(number(r,"metadata_revision",1)+1);catalog_record(r);return r;
}
json Storage::run_recovery(json j){
 auto persist=[&]{Stmt q(catalog_,"UPDATE maintenance_jobs SET json=?2 WHERE id=?1");q.bind(1,j.at("id").get<std::string>());q.bind(2,j.dump());q.step();};
 try{
  auto r=j.at("record");auto id=r.at("id").get<std::string>();auto source=record_path(r);local_tree_path(source);
  auto base=j["payload"].contains("destination_dir")?from_utf8(j["payload"]["destination_dir"]):root_/"recoveries";
  auto parent=fs::absolute(base/from_utf8("revision-"+j.at("id").get<std::string>())).lexically_normal();local_tree_path(parent);
  auto final=parent/from_utf8(id),stage=parent/from_utf8(".perfcat-recover-"+j.at("id").get<std::string>());
  if(j.value("phase","")=="queued"){
   fs::create_directories(parent);if(fs::exists(final)||fs::exists(stage))throw Error("recovery_exists","恢复目标已存在，不会覆盖");
   uint64_t needed=2ULL*1024*1024*1024;for(auto&entry:fs::recursive_directory_iterator(source)){local_tree_path(entry.path());if(entry.is_regular_file()){auto size=entry.file_size();if(size>UINT64_MAX-needed)throw Error("recovery_size","恢复源大小超出可支持范围");needed+=size;}}if(fs::space(parent).available<needed)throw Error("disk_space","恢复目标需要完整副本与2GiB预留空间");
   fs::create_directory(stage);j["status"]="running";j["phase"]="copying";j["staging"]=utf8_path(stage);j["destination"]=utf8_path(final);persist();
   prepare_recovery_database(source,stage,r);
   r["data_path"]=utf8_path(final);r["lifecycle"]="ended";r["persistence"]="recovered_partial";if(r.value("integrity","")!="partial_corruption")r["integrity"]="uncertain";r["settlement"]="interrupted";r["recovery_required"]=false;r["sealed_data_revision"]=dec(number(r,"sealed_data_revision")+1);
   if(!r.contains("recovery_sources"))r["recovery_sources"]=json::array();r["recovery_sources"].push_back({{"path",utf8_path(source)},{"sealed_data_revision",j["record"].value("sealed_data_revision","0")},{"reason","保留原始已提交版本；恢复不推断未提交数据"}});
   {Db shadow(stage/"session.sqlite",false);store_meta(shadow.p,r);exec(shadow.p,"PRAGMA wal_checkpoint(TRUNCATE)");}
   sync_record_file(stage/"session.sqlite");j["record"]=r;j["local_record_id"]=id;j["database_sha256"]=sha256_file(stage/"session.sqlite");
   json publication={{"schema_version",1},{"job_id",j.at("id")},{"record",r},{"files",json::array()}};
   for(auto name:{"session.sqlite","recovery-gaps.ndjson"})if(fs::exists(stage/name))publication["files"].push_back({{"path",name},{"sha256",sha256_file(stage/name)},{"bytes",dec(fs::file_size(stage/name))}});
   {std::ofstream file(stage/"recovery-publication.json",std::ios::binary|std::ios::trunc);file<<publication.dump();file.close();if(!file)throw Error("recovery_publication","无法写恢复发布日志");}sync_record_file(stage/"recovery-publication.json");j["publication_sha256"]=sha256_file(stage/"recovery-publication.json");
   j["phase"]="publish_prepared";persist();
  }
  if(j.value("phase","")=="publish_prepared"){
   if(!fs::exists(final)&&fs::exists(stage))fs::rename(stage,final);
   j["phase"]="destination_published";persist();
  }
  if(j.value("phase","")=="destination_published"){
   local_tree_path(final);if(!fs::is_regular_file(final/"session.sqlite")||sha256_file(final/"session.sqlite")!=j.at("database_sha256").get<std::string>())throw Error("recovery_verification","已发布恢复副本校验失败，原记录仍权威");
   if(j.contains("publication_sha256")&&sha256_file(final/"recovery-publication.json")!=j.at("publication_sha256").get<std::string>())throw Error("recovery_verification","恢复发布日志校验失败，原记录仍权威");
   r=j.at("record");exec(catalog_,"BEGIN IMMEDIATE");try{catalog_record(r);j["phase"]="pointer_switched";persist();exec(catalog_,"COMMIT");}catch(...){sqlite3_exec(catalog_,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
  }
  if(j.value("phase","")=="pointer_switched"){j["phase"]="complete";j["status"]="succeeded";persist();}
 }catch(const std::exception&e){j["status"]="failed";j["error"]=e.what();persist();}
 return j;
}
