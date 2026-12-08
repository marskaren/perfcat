static void copy_verified_blocks(const fs::path&source,const fs::path&stage,const std::string&id,uint64_t sequence,const std::string&anchor,json&r,sqlite3*rebuild=nullptr){
 fs::create_directory(stage/"blocks");
 auto checked=verify_prefix(source/"blocks",id,sequence,anchor,[&](const json&descriptor,const json&sample){
  if(rebuild){
   insert_sample(rebuild,sample);
   if(sample.contains("raw")&&sample["raw"].contains("marker")){auto&m=sample["raw"]["marker"];Stmt marker(rebuild,"INSERT INTO markers(id,host_ns,json) VALUES(?1,?2,?3)");marker.bind(1,m.at("id").get<std::string>());marker.bind(2,static_cast<int64_t>(number(m,"host_time_ns")));marker.bind(3,m.dump());marker.step();}
   Stmt block(rebuild,"INSERT INTO raw_blocks(sequence,relative_path,bytes,sha256,previous_sha256) VALUES(?1,?2,?3,?4,?5)");block.bind(1,static_cast<int64_t>(number(descriptor,"sequence")));block.bind(2,descriptor.at("relative_path").get<std::string>());block.bind(3,static_cast<int64_t>(number(descriptor,"bytes")));block.bind(4,descriptor.at("sha256").get<std::string>());block.bind(5,descriptor.at("previous_sha256").get<std::string>());block.step();
  }
  auto relative=from_utf8(descriptor.at("relative_path").get<std::string>());fs::copy_file(source/"blocks"/relative,stage/"blocks"/relative,fs::copy_options::none);sync_record_file(stage/"blocks"/relative);if(sha256_file(stage/"blocks"/relative)!=descriptor.at("sha256").get<std::string>())throw Error("recovery_block_copy","恢复块副本校验失败");
 });
 if(rebuild){Stmt watermark(rebuild,"INSERT INTO committed_watermark(id,sequence,sha256) VALUES(1,?1,?2)");watermark.bind(1,static_cast<int64_t>(sequence));watermark.bind(2,anchor);watermark.step();}
 r["persisted_watermark"]={{"sequence",dec(sequence)},{"sha256",anchor}};r["recovery_unconfirmed_tail_count"]=checked.value("orphan_count",json("0"));
}
static void prepare_recovery_database(const fs::path&source,const fs::path&stage,json&r){
 const auto id=r.at("id").get<std::string>();bool rebuilt=false;
 try{
  Db original(source/"session.sqlite");Db shadow(stage/"session.sqlite",false);auto*backup=sqlite3_backup_init(shadow.p,"main",original.p,"main");if(!backup)throw Error("recovery_backup",sqlite3_errmsg(shadow.p));
  int rc=SQLITE_OK;while(rc==SQLITE_OK)rc=sqlite3_backup_step(backup,256);auto finished=sqlite3_backup_finish(backup);if(rc!=SQLITE_DONE||finished!=SQLITE_OK)throw Error("recovery_backup","无法读取原索引已提交数据");
  Stmt integrity(shadow.p,"PRAGMA integrity_check");if(integrity.step()!=SQLITE_ROW||integrity.str(0)!="ok")throw Error("recovery_corrupt","原索引完整性校验失败");
 }catch(const std::exception&){
  auto anchor=r.value("persisted_watermark",json::object());auto confirmed=number(anchor,"sequence");if(!confirmed||anchor.value("sha256","").size()!=64||!fs::is_directory(source/"blocks"))throw Error("recovery_no_verified_prefix","原索引不可读，且没有可验证的已确认原始块水位；原记录已保留，不能猜测恢复");
  for(auto suffix:{"session.sqlite","session.sqlite-wal","session.sqlite-shm"}){auto file=stage/suffix;local_tree_path(file);if(fs::exists(file))fs::remove(file);}
  Db shadow(stage/"session.sqlite",false);create_record_schema(shadow.p,r.value("data_schema_version",1));exec(shadow.p,"BEGIN IMMEDIATE");try{copy_verified_blocks(source,stage,id,confirmed,anchor.at("sha256"),r,shadow.p);exec(shadow.p,"COMMIT");}catch(...){sqlite3_exec(shadow.p,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
  r["recovery_method"]="confirmed_raw_block_prefix";rebuilt=true;
 }
 if(!rebuilt){Db shadow(stage/"session.sqlite");Stmt table(shadow.p,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='committed_watermark'");if(table.step()==SQLITE_ROW){Stmt watermark(shadow.p,"SELECT sequence,sha256 FROM committed_watermark WHERE id=1");if(watermark.step()==SQLITE_ROW)copy_verified_blocks(source,stage,id,static_cast<uint64_t>(sqlite3_column_int64(watermark.p,0)),watermark.str(1),r);else r.erase("persisted_watermark");}else r.erase("persisted_watermark");r["recovery_method"]="verified_sqlite_committed_snapshot";}
 {Db shadow(stage/"session.sqlite",false);{Stmt count(shadow.p,"SELECT COUNT(*),MIN(host_ns),MAX(host_ns) FROM samples");count.step();r["sample_count"]=sqlite3_column_int64(count.p,0);if(!number(r,"actual_start_host_ns"))r["actual_start_host_ns"]=dec(sqlite3_column_int64(count.p,1));if(!number(r,"end_host_ns"))r["end_host_ns"]=dec(sqlite3_column_int64(count.p,2));}
  {Stmt integrity(shadow.p,"PRAGMA integrity_check");if(integrity.step()!=SQLITE_ROW||integrity.str(0)!="ok")throw Error("recovery_validation","重建索引未通过完整性检查");}
 }
#ifdef PERFCAT_BUILD_EXPORT
 if(r.contains("attachment_manifest"))for(auto&name:archive_attachment_names(r)){
  auto destination=stage/from_utf8(name);local_tree_path(destination);fs::create_directories(destination.parent_path());if(name=="attachments/manifest.json"){std::ofstream out(destination,std::ios::binary);out<<r.at("attachment_manifest").dump(2);out.flush();if(!out)throw Error("attachment_recovery","恢复附件清单写入失败");}
  else{auto input=source/from_utf8(name);local_tree_path(input);auto relative=name.substr(12);auto files=r["attachment_manifest"]["files"];auto expected=std::find_if(files.begin(),files.end(),[&](auto&f){return f.at("path")==relative;});if(expected==files.end()||sha256_file(input)!=expected->at("sha256").template get<std::string>())throw Error("attachment_recovery","附件校验失败，原记录保持可读取");fs::copy_file(input,destination);if(sha256_file(destination)!=expected->at("sha256").template get<std::string>())throw Error("attachment_recovery","附件恢复副本校验失败");}sync_record_file(destination);
 }
#endif
 if(r.contains("recovery_gaps_file")){
  if(r["recovery_gaps_file"]!="recovery-gaps.ndjson")throw Error("recovery_sidecar_path","缺口清单不是受管相对文件");
  const auto input=source/"recovery-gaps.ndjson",output=stage/"recovery-gaps.ndjson";local_tree_path(input);
  if(!fs::is_regular_file(input)||fs::file_size(input)>256ULL*1024*1024)throw Error("recovery_sidecar_missing","缺口清单缺失或超过恢复预算，原记录已保留");
  const auto hash=sha256_file(input);fs::copy_file(input,output,fs::copy_options::none);sync_record_file(output);if(sha256_file(output)!=hash)throw Error("recovery_sidecar_hash","恢复缺口清单副本校验失败");
 }
}
