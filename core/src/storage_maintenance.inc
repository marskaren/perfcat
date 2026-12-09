static void local_tree_path(const fs::path& path){
 auto absolute=fs::absolute(path).lexically_normal();
 if(absolute.native().starts_with(from_utf8("\\\\").native()))throw Error("network_path","此操作要求本地磁盘路径");
 for(auto at=absolute;!at.empty();at=at.parent_path()){
#ifdef _WIN32
  auto attributes=GetFileAttributesW(at.c_str());if(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_REPARSE_POINT))throw Error("maintenance_link","拒绝包含重解析点或链接的路径");
#else
  if(fs::is_symlink(fs::symlink_status(at)))throw Error("maintenance_link","拒绝包含链接的路径");
#endif
  if(at==at.root_path())break;
 }
}
static void sync_record_file(const fs::path&file){
#ifdef _WIN32
 auto h=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);if(h==INVALID_HANDLE_VALUE)throw Error("move_flush","无法同步移动副本");auto ok=FlushFileBuffers(h);CloseHandle(h);if(!ok)throw Error("move_flush","移动副本尚未持久化");
#else
 auto fd=::open(file.c_str(),O_RDWR);if(fd<0)throw Error("move_flush","无法同步移动副本");auto result=fsync(fd);close(fd);if(result)throw Error("move_flush","移动副本尚未持久化");
#endif
}
fs::path Storage::record_path(const json&r)const{
 auto id=r.at("id").get<std::string>();if(!safe_id(id))throw Error("record_id","记录标识无效");
 auto path=r.contains("data_path")?from_utf8(r.at("data_path").get<std::string>()):root_/"records"/id;
 path=fs::absolute(path).lexically_normal();local_tree_path(path);
 if(path.filename()!=from_utf8(id)||fs::is_symlink(fs::symlink_status(path)))throw Error("record_path","记录路径身份不匹配或是链接");
 return path;
}
fs::path Storage::save_directory()const{Stmt q(catalog_,"SELECT value FROM settings WHERE key='save_directory'");if(q.step()==SQLITE_ROW)return from_utf8(q.str(0));return fs::absolute(root_/"records").lexically_normal();}
void Storage::set_save_directory(const fs::path&input){
 auto path=fs::absolute(input).lexically_normal();local_tree_path(path);fs::create_directories(path);if(fs::space(path).available<2ULL*1024*1024*1024)throw Error("disk_space","默认保存目录至少需要2GiB可用空间");
 auto probe=path/from_utf8(".perfcat-write-probe-"+unique_id());{std::ofstream out(probe,std::ios::binary|std::ios::trunc);if(!out)throw Error("save_directory","保存目录不可写");out<<"perfcat directory write probe\n";out.flush();if(!out)throw Error("save_directory","保存目录写入失败");}try{sync_record_file(probe);fs::remove(probe);}catch(...){std::error_code ignored;fs::remove(probe,ignored);throw;}
 Stmt q(catalog_,"INSERT INTO settings(key,value) VALUES('save_directory',?1) ON CONFLICT(key) DO UPDATE SET value=excluded.value");q.bind(1,utf8_path(path));q.step();
}
void Storage::reset_save_directory(){
 auto path=fs::absolute(root_/"records").lexically_normal();local_tree_path(path);fs::create_directories(path);if(fs::space(path).available<2ULL*1024*1024*1024)throw Error("disk_space","默认保存目录至少需要2GiB可用空间");
 auto probe=path/from_utf8(".perfcat-write-probe-"+unique_id());{std::ofstream out(probe,std::ios::binary|std::ios::trunc);if(!out)throw Error("save_directory","保存目录不可写");out<<"perfcat directory write probe\n";out.flush();if(!out)throw Error("save_directory","保存目录写入失败");}try{sync_record_file(probe);fs::remove(probe);}catch(...){std::error_code ignored;fs::remove(probe,ignored);throw;}
 Stmt q(catalog_,"DELETE FROM settings WHERE key='save_directory'");q.step();
}
json Storage::edit_metadata(const std::string&id,const std::string&expected,const json&changes){
 auto r=record(id);if(r.value("lifecycle","")!="ended")throw Error("record_active","只能修改已封存记录的备注");
 if(r.value("metadata_revision","1")!=expected)throw Error("metadata_changed","记录标签已变化，请重新读取后编辑");
 if(changes.contains("name")){auto name=changes.at("name").get<std::string>();if(name.empty()||name.size()>1000)throw Error("invalid_name","名称须为1到1000字节");r["name"]=name;}
 if(changes.contains("notes")){auto notes=changes.at("notes").get<std::string>();if(notes.size()>10000)throw Error("notes_limit","备注过长");r["notes"]=notes;}
 if(changes.contains("tags")){auto tags=changes.at("tags");if(!tags.is_array()||tags.size()>50)throw Error("tags_limit","最多50个标签");for(auto&t:tags)if(!t.is_string()||t.get<std::string>().size()>200)throw Error("invalid_tag","标签格式或长度无效");r["tags"]=tags;}
 r["metadata_revision"]=dec(number(r,"metadata_revision",1)+1);catalog_record(r);return r;
}
json Storage::reanalyze(const std::string&id,const std::string&expected,const json&config){
 auto r=record(id);if(r.value("lifecycle","")!="ended")throw Error("record_active","只能重算已封存记录");
 if(r.value("analysis_revision","1")!=expected)throw Error("analysis_changed","分析规则已变化，请重新读取后编辑");
 if(!config.contains("target_fps")||(!config["target_fps"].is_null()&&!config["target_fps"].is_number()))throw Error("invalid_fps","目标帧率必须为数字或未知");
 if(config["target_fps"].is_number()){auto fps=config["target_fps"].get<double>();if(!std::isfinite(fps)||fps<=0||fps>480)throw Error("invalid_fps","目标帧率应大于0且不超过480");}
 auto expectation=config.value("update_expectation","unknown");if(expectation!="unknown"&&expectation!="continuous"&&expectation!="on_demand")throw Error("invalid_expectation","更新预期无效");
 Db d(record_path(r)/"session.sqlite");bool source=false;Stmt columns(d.p,"PRAGMA table_info(frames)");while(columns.step()==SQLITE_ROW)if(columns.str(1)=="interval_valid")source=true;
 if(!source&&std::find(r["selected_metrics"].begin(),r["selected_metrics"].end(),"slow_frames")!=r["selected_metrics"].end())throw Error("analysis_source_unavailable","此旧记录缺少慢帧重算所需的连续性证据");
 if(config.contains("scene_occurrence_id")&&!config["scene_occurrence_id"].is_null()&&!config["scene_occurrence_id"].get<std::string>().empty()){
  auto scene=config.at("scene_occurrence_id").get<std::string>();Stmt marker(d.p,"SELECT host_ns,json FROM markers WHERE id=?1");marker.bind(1,scene);if(marker.step()!=SQLITE_ROW)throw Error("scene_missing","场景片段不存在");auto begin=static_cast<uint64_t>(sqlite3_column_int64(marker.p,0));auto raw=json::parse(marker.str(1));if(raw.value("kind","scene")!="scene")throw Error("not_scene","所选标记不是场景片段");uint64_t end=number(r,"end_host_ns");Stmt next(d.p,"SELECT MIN(host_ns) FROM markers WHERE host_ns>?1 AND (json_extract(json,'$.kind')='scene' OR json_extract(json,'$.kind') IS NULL)");next.bind(1,static_cast<int64_t>(begin));if(next.step()==SQLITE_ROW&&sqlite3_column_type(next.p,0)!=SQLITE_NULL)end=std::min(end,static_cast<uint64_t>(sqlite3_column_int64(next.p,0)));if(end<=begin)throw Error("empty_scene","场景片段没有正时长");
  r["analysis_overrides"][scene]={{"scene_occurrence_id",scene},{"from_host_ns",dec(begin)},{"to_host_ns",dec(end)},{"target_fps",config["target_fps"]},{"update_expectation",expectation}};
  if(r["analysis_overrides"].size()>256)throw Error("analysis_limit","场景修订数量超过256，请缩减历史修订");r["comparison_conditions"]["target_fps"]={{"value",nullptr},{"source","mixed_scene_analysis_overrides"}};
 }else r["analysis_config"]={{"target_fps",config["target_fps"]},{"update_expectation",expectation}};
 r["analysis_revision"]=dec(number(r,"analysis_revision",1)+1);catalog_record(r);return r;
}
json Storage::maintenance(const std::string&id){Stmt s(catalog_,"SELECT json FROM maintenance_jobs WHERE id=?1");s.bind(1,id);if(s.step()!=SQLITE_ROW)throw Error("maintenance_missing","维护任务不存在");return json::parse(s.str(0));}
json Storage::maintenance_list(){json jobs=json::array();Stmt s(catalog_,"SELECT json FROM maintenance_jobs ORDER BY rowid DESC LIMIT 100");while(s.step()==SQLITE_ROW)jobs.push_back(json::parse(s.str(0)));return jobs;}
json Storage::disk_usage(const std::string&id){auto r=record(id);uint64_t bytes=0,files=0;std::set<fs::path>paths;paths.insert(record_path(r));if(r.contains("recovery_sources"))for(auto&source:r["recovery_sources"])paths.insert(fs::absolute(from_utf8(source.at("path").get<std::string>())).lexically_normal());for(auto&path:paths){local_tree_path(path);if(path.filename()!=from_utf8(id))throw Error("record_path","保留版本路径身份无效");if(!fs::exists(path))continue;for(auto&entry:fs::recursive_directory_iterator(path)){local_tree_path(entry.path());if(entry.is_regular_file()){bytes+=entry.file_size();files++;}}}return {{"record_id",id},{"disk_bytes",dec(bytes)},{"file_count",dec(files)},{"retained_version_count",paths.empty()?0:paths.size()-1},{"total_version_count",paths.size()},{"includes_external_exports",false}};}
json Storage::retry_maintenance(const std::string&id){auto job=maintenance(id);if(job.value("status","")!="failed")return job;auto phase=job.value("phase","");if(phase=="delete_committed"||phase=="publish_prepared"||phase=="destination_published"||phase=="pointer_switched"){job["status"]="queued_recovery";job["error"]="";Stmt q(catalog_,"UPDATE maintenance_jobs SET json=?2 WHERE id=?1");q.bind(1,id);q.bind(2,job.dump());q.step();return job;}
 if(job.contains("staging")){auto stage=fs::absolute(from_utf8(job.at("staging").get<std::string>())).lexically_normal();auto expected=job.value("type","")=="recover"?".perfcat-recover-"+id:".perfcat-move-"+id;if(stage.filename()!=from_utf8(expected))throw Error("staging_ownership","暂存目录不属于该维护任务");local_tree_path(stage);if(fs::exists(stage))fs::remove_all(stage);}
 auto next=queue_maintenance(job.at("type"),job.at("record_id"),job.at("payload"));job["status"]="abandoned";job["replaced_by"]=next.at("id");Stmt q(catalog_,"UPDATE maintenance_jobs SET json=?2 WHERE id=?1");q.bind(1,id);q.bind(2,job.dump());q.step();return next;}
json Storage::queue_maintenance(const std::string&type,const std::string&id,const json&payload){
 if(type!="delete"&&type!="move"&&type!="recover")throw Error("maintenance_type","维护类型无效");auto r=record(id);if(r.value("lifecycle","")!="ended")throw Error("record_active","维护前请先结束并保存测试");
 auto source=record_path(r);if(type=="delete"&&!payload.value("confirmed",false))throw Error("confirmation_required","删除原始记录前必须明确确认");
 json j={{"id",unique_id()},{"record_id",id},{"type",type},{"status","queued"},{"phase","queued"},{"source",utf8_path(source)},{"payload",payload},{"record",r},{"error",""}};
 Stmt s(catalog_,"INSERT INTO maintenance_jobs(id,json) VALUES(?1,?2)");s.bind(1,j["id"].get<std::string>());s.bind(2,j.dump());s.step();return j;
}
json Storage::run_maintenance(const std::string&id){
 auto j=maintenance(id);auto persist=[&]{Stmt q(catalog_,"UPDATE maintenance_jobs SET json=?2 WHERE id=?1");q.bind(1,id);q.bind(2,j.dump());q.step();};
 if(j.value("type","")=="recover")return run_recovery(j);
 auto safe_tree=[](const fs::path&path,const std::string&record_id){
  auto normalized=fs::absolute(path).lexically_normal();local_tree_path(normalized);if(normalized.filename()!=from_utf8(record_id)||normalized==normalized.root_path())throw Error("maintenance_path","维护路径不属于该记录");
  if(fs::exists(normalized)){if(fs::is_symlink(fs::symlink_status(normalized)))throw Error("maintenance_link","拒绝维护链接目录");for(auto&e:fs::recursive_directory_iterator(normalized))local_tree_path(e.path());}
  return normalized;
 };
 try{
  auto record_id=j.at("record_id").get<std::string>();auto source=safe_tree(from_utf8(j.at("source").get<std::string>()),record_id);
  auto type=j.at("type").get<std::string>();auto r=j.at("record");
  if(type=="delete"){
   if(j.value("phase","")=="queued"){j["status"]="running";j["phase"]="delete_committed";persist();r["maintenance_state"]="deleting";catalog_record(r);}
   if(fs::exists(source))fs::remove_all(source);
   if(r.contains("recovery_sources"))for(auto&retained:r["recovery_sources"]){auto previous=safe_tree(from_utf8(retained.at("path").get<std::string>()),record_id);if(previous!=source&&fs::exists(previous))fs::remove_all(previous);}
   exec(catalog_,"BEGIN IMMEDIATE");try{Stmt remove(catalog_,"DELETE FROM records WHERE id=?1");remove.bind(1,record_id);remove.step();j["status"]="succeeded";j["phase"]="complete";persist();exec(catalog_,"COMMIT");}catch(...){sqlite3_exec(catalog_,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
   return j;
  }
  auto parent=fs::absolute(from_utf8(j["payload"].at("destination_dir").get<std::string>())).lexically_normal();
  local_tree_path(parent);
  auto final=parent/from_utf8(record_id),stage=parent/from_utf8(".perfcat-move-"+id);
  if(final==source)throw Error("same_path","目标位置与当前位置相同");
  auto rel=parent.lexically_relative(source);if(!rel.empty()&&*rel.begin()!=from_utf8(".."))throw Error("nested_path","不能将记录移动到自己的子目录");
  auto phase=j.value("phase","");
  if(phase=="queued"||phase=="copying"){
   if(fs::exists(final))throw Error("destination_exists","目标记录目录已存在，不会覆盖");
   fs::create_directories(parent);if(fs::exists(stage))throw Error("staging_exists","上次移动暂存仍存在，请先处理恢复任务");
   fs::create_directory(stage);j["phase"]="copying";j["status"]="running";j["destination"]=utf8_path(final);j["staging"]=utf8_path(stage);j["files"]=json::array();persist();
   for(auto&e:fs::recursive_directory_iterator(source)){local_tree_path(e.path());auto relative=e.path().lexically_relative(source);auto dest=stage/relative;if(e.is_directory()){fs::create_directories(dest);continue;}if(!e.is_regular_file())throw Error("unsupported_file","记录包含非普通文件");fs::create_directories(dest.parent_path());fs::copy_file(e.path(),dest,fs::copy_options::none);sync_record_file(dest);auto hash=sha256_file(e.path());if(sha256_file(dest)!=hash)throw Error("copy_verification","移动副本校验失败");j["files"].push_back({{"path",utf8_path(relative)},{"sha256",hash},{"bytes",dec(fs::file_size(dest))}});}
   j["phase"]="publish_prepared";persist();fs::rename(stage,final);j["phase"]="destination_published";persist();
  }
  if(j.value("phase","")=="publish_prepared"){
   if(!fs::exists(final)&&fs::exists(stage)){local_tree_path(stage);fs::rename(stage,final);}
   j["phase"]="destination_published";persist();
  }
  if(j.value("phase","")=="destination_published"){
   for(auto&f:j.at("files")){auto file=final/from_utf8(f.at("path").get<std::string>());if(!fs::is_regular_file(file)||fs::file_size(file)!=number(f,"bytes")||sha256_file(file)!=f.at("sha256").get<std::string>())throw Error("move_verification","目标副本校验失败，原记录仍为权威版本");}
   r["data_path"]=utf8_path(final);exec(catalog_,"BEGIN IMMEDIATE");try{catalog_record(r);j["phase"]="pointer_switched";persist();exec(catalog_,"COMMIT");}catch(...){sqlite3_exec(catalog_,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
  }
  if(j.value("phase","")=="pointer_switched"){
   if(!fs::is_regular_file(final/"session.sqlite"))throw Error("move_destination_missing","已切换的目标记录缺失，保留旧副本供恢复");
   if(fs::exists(source))fs::remove_all(source);j["phase"]="complete";j["status"]="succeeded";j["record"]=r;persist();
  }
 }catch(const std::exception&e){j["status"]="failed";j["error"]=e.what();persist();}
 return j;
}
void Storage::recover_maintenance(){
 auto jobs=maintenance_list();for(auto&job:jobs){auto phase=job.value("phase","");if(job.value("status","")=="succeeded")continue;
  if(phase=="delete_committed"||phase=="destination_published"||phase=="pointer_switched"||phase=="publish_prepared"||phase=="queued")job["status"]="queued_recovery";
  else if(phase=="copying"){job["status"]="failed";job["error"]="移动复制阶段中断；原记录保持权威，暂存目录保留以供核实";}
  Stmt q(catalog_,"UPDATE maintenance_jobs SET json=?2 WHERE id=?1");q.bind(1,job.at("id").get<std::string>());q.bind(2,job.dump());q.step();
 }
}
json Storage::register_import(const std::string&job_id,json r,const fs::path&published){
 auto id=r.at("id").get<std::string>();if(!safe_id(id))throw Error("import_id","导入本地标识无效");
 auto path=fs::absolute(published).lexically_normal(),expected=fs::absolute(root_/"records"/from_utf8(id)).lexically_normal();
 std::optional<json>registered;try{registered=record(id);}catch(const Error&){}
 if(path!=expected&&(!registered||record_path(*registered)!=path))throw Error("import_path","导入发布路径既不属于管理目录，也不是已登记的移动记录");
 local_tree_path(path);
 Db d(path/"session.sqlite");Stmt integrity(d.p,"PRAGMA integrity_check");if(integrity.step()!=SQLITE_ROW||integrity.str(0)!="ok")throw Error("import_database","导入数据库完整性校验失败");
 Stmt metadata(d.p,"SELECT json FROM metadata WHERE id=1");if(metadata.step()!=SQLITE_ROW)throw Error("import_metadata","导入元数据缺失");auto actual=json::parse(metadata.str(0));if(actual.value("id","")!=id)throw Error("import_identity","数据库与导入身份不一致");
 r["data_path"]=utf8_path(path);r["lifecycle"]="ended";r["cleanup"]="not_required";
 exec(catalog_,"BEGIN IMMEDIATE");try{
  Stmt existing(catalog_,"SELECT json FROM records WHERE id=?1");existing.bind(1,id);if(existing.step()==SQLITE_ROW){auto prior=json::parse(existing.str(0));if(prior.value("data_path","")!=utf8_path(path))throw Error("import_conflict","本地记录ID冲突");r=prior;}else catalog_record(r);
  Stmt ack(catalog_,"INSERT INTO import_publications(job_id,record_id) VALUES(?1,?2) ON CONFLICT(job_id) DO NOTHING");ack.bind(1,job_id);ack.bind(2,id);ack.step();exec(catalog_,"COMMIT");
 }catch(...){sqlite3_exec(catalog_,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
 return r;
}
