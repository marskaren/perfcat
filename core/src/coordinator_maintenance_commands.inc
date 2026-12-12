bool Coordinator::handle_maintenance_commands(const json&c,const std::string&name,const json&p,uint64_t now){
if(name=="edit_record_metadata"){
 if(maintenance_blocking())throw Error("maintenance_busy","记录维护进行中，请稍后编辑");
 auto record=storage_.edit_metadata(p.at("record_id"),p.at("expected_metadata_revision"),p);response(c,{{"record",record}});return true;
}
if(name=="preserve_recovery"){
 if(active(lifecycle_)||maintenance_blocking())throw Error("maintenance_busy","请等待采集与维护结束");auto r=storage_.preserve_recovery(p.at("record_id"));recovery_pending_=storage_.has_pending_recovery();response(c,{{"record",r}});emit();return true;
}
if(name=="recover_record"){
 auto id=p.at("record_id").get<std::string>();require_maintenance_idle(id);auto job=storage_.queue_maintenance("recover",id,p);auto job_id=job.at("id").get<std::string>();maintenance_busy_=true;maintenance_jobs_=storage_.maintenance_list();async(json::object(),"maintenance",[this,job_id]{return storage_.run_maintenance(job_id);});response(c,{{"job_id",job_id},{"job",job}});emit();return true;
}
if(name=="reanalyze_record"){
 auto id=p.at("record_id").get<std::string>();require_maintenance_idle(id);maintenance_busy_=true;
 async(c,"reanalyze_record",[this,p,id]{auto r=storage_.reanalyze(id,p.at("expected_analysis_revision"),p);auto result=storage_.read(id,0,0);return json{{"record",r},{"summary",result["summary"]}};});emit();return true;
}
if(name=="move_record"||name=="delete_record"){
 auto id=p.at("record_id").get<std::string>();require_maintenance_idle(id);
 auto job=storage_.queue_maintenance(name=="move_record"?"move":"delete",id,p);
 maintenance_busy_=true;maintenance_jobs_=storage_.maintenance_list();auto job_id=job["id"].get<std::string>();
 async(json::object(),"maintenance",[this,job_id]{return storage_.run_maintenance(job_id);});response(c,{{"job_id",job_id},{"job",job}});emit();return true;
}
if(name=="get_maintenance"){auto job=storage_.maintenance(p.at("job_id"));if(job.contains("files")){job["verified_file_count"]=job["files"].size();job.erase("files");}response(c,job);return true;}
if(name=="retry_maintenance"){
 auto old=storage_.maintenance(p.at("job_id"));require_maintenance_idle(old.at("record_id"));auto job=storage_.retry_maintenance(p.at("job_id"));auto job_id=job.at("id").get<std::string>();maintenance_busy_=true;maintenance_jobs_=storage_.maintenance_list();async(json::object(),"maintenance",[this,job_id]{return storage_.run_maintenance(job_id);});response(c,{{"job_id",job_id},{"job",job}});emit();return true;
}
if(name=="record_disk_usage"){auto id=p.at("record_id").get<std::string>();if(record_maintenance_busy(id))throw Error("maintenance_busy","该记录正在维护");async(c,"read_record",[this,id]{return storage_.disk_usage(id);});return true;}
#ifdef PERFCAT_BUILD_EXPORT
if(name=="export_archive"){
 if(maintenance_blocking())throw Error("maintenance_busy","记录维护进行中，请稍后导出");
 auto id=p.at("record_id").get<std::string>();auto r=storage_.record(id);
 auto output=p.value("output_file","").empty()?reports_directory_/from_utf8(report_folder_name(r,unique_id())+"_数据包")/"record.aprof":report_output_path(reports_directory_,p,"output_file");
 response(c,archives_->export_record(r,storage_.record_path(r)/"session.sqlite",output,c.at("command_id"),"row_blocks_v1",p.value("output_file","").empty()?"reports":""));emit();return true;
}
if(name=="import_archive"){
 require_maintenance_idle();if(exports_&&exports_->busy())throw Error("export_busy","请等待当前报告导出完成后导入记录");
 response(c,archives_->import_record(from_utf8(p.at("source_file").get<std::string>()),c.at("command_id"),p.value("force_copy",false),storage_.root()/"history.sqlite",p.value("recover_partial",false),p.value("expected_archive_sha256",std::string(""))));emit();return true;
}
if(name=="get_archive"){response(c,archives_->get(p.at("job_id")));return true;}
if(name=="cancel_archive"){response(c,archives_->cancel(p.at("job_id")));emit();return true;}
if(name=="retry_archive"){
 auto job=archives_->get(p.at("job_id"));if(job.value("kind","")=="import")require_maintenance_idle();
 response(c,archives_->retry(p.at("job_id")));emit();return true;
}
#endif
 return false;
}
