bool Coordinator::maintenance_blocking()const{
 if(maintenance_busy_)return true;
 for(auto&job:maintenance_jobs_)if(job.value("status","")=="queued_recovery"||job.value("status","")=="queued"||job.value("status","")=="running")return true;
#ifdef PERFCAT_BUILD_EXPORT
 if(archives_)for(auto&job:archives_->snapshot())if(job.value("kind","")=="import"){
  auto status=job.value("status","");if(status!="succeeded"&&status!="failed"&&status!="cancelled")return true;
 }
#endif
 return false;
}
bool Coordinator::record_maintenance_busy(const std::string&id)const{
 for(auto&job:maintenance_jobs_){auto status=job.value("status","");if(job.value("record_id","")==id&&(status=="queued"||status=="queued_recovery"||status=="running"))return true;}
 for(auto&pending:pending_)if(pending.kind=="reanalyze_record"&&pending.command.value("payload",json::object()).value("record_id","")==id)return true;
 return false;
}
void Coordinator::require_maintenance_idle(const std::string&id)const{
 if(operation_active()||start_target_pending_||!preparing_sources_.empty()||active(lifecycle_)||probe_command_||maintenance_blocking())throw Error("maintenance_busy","请先结束测试并等待当前维护完成");
 if(!final_summary_record_.is_null())throw Error("read_reference","历史记录正在读取，请稍后重试维护");
 for(auto&p:pending_)if(p.kind=="read_record"||p.kind=="compare_records"||p.kind=="export_preparation"||p.kind=="final_summary")throw Error("read_reference","历史记录正在读取，请稍后重试维护");
#ifdef PERFCAT_BUILD_EXPORT
 if((exports_&&exports_->busy())||(archives_&&archives_->busy()))throw Error("background_jobs","请等待当前排队或运行中的导出结束后再维护记录");
 auto references=[&](const json&jobs){for(auto&job:jobs)if(job.value("source_reference",false)){if(id.empty()||job.value("record_id","")==id)return true;if(job.contains("source_record_ids"))for(auto&source:job["source_record_ids"])if(source==id)return true;}return false;};
 if(exports_&&references(exports_->snapshot()))throw Error("export_reference","此记录仍被导出引用；请等待完成，或明确取消/放弃失败导出后再维护");
 if(archives_&&references(archives_->snapshot()))throw Error("archive_reference","此记录仍被数据包导出引用；请等待或取消该导出后再维护");
#endif
}
