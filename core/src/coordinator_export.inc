json Coordinator::export_snapshot()const{
#ifdef PERFCAT_BUILD_EXPORT
 return exports_?job_projection(exports_->snapshot()):json::array();
#else
 return json::array();
#endif
}
json Coordinator::archive_snapshot()const{
#ifdef PERFCAT_BUILD_EXPORT
 return archives_?job_projection(archives_->snapshot()):json::array();
#else
 return json::array();
#endif
}
#ifdef PERFCAT_BUILD_EXPORT
static json prepare_export_record(Storage&storage,json record,const fs::path&cancel){
 std::atomic<uint64_t> last_check{0};auto checkpoint=[&]{const auto now=host_now_ns(),previous=last_check.load();if(previous&&now>=previous&&now-previous<20'000'000ULL)return;last_check=now;for(;;){if(fs::exists(cancel))throw Error("export_cancelled","报告准备已取消");if(!fs::exists(cancel.parent_path()/"hold.json"))break;std::this_thread::sleep_for(std::chrono::milliseconds(20));}};
 auto read=[&](const json&r){auto data=storage.report_dataset(r,checkpoint);report::AnalysisTask task(*data,data->metadata.at("initial_selection"));while(!task.step())checkpoint();auto result=task.finish();result["markers"]=data->metadata.at("labels");return result;};
 auto attachments=[&](json&r,const json&analysis){
  const auto available=report::decode_ranges(analysis.at("available_ranges"));auto files=json::array();
  for(const auto&file:r.value("_report_attachment_files",json::array())){
   if(r.contains("_comparison")&&file.value("record_side","")=="A")continue;
   if(r.value("_report_selected_only",false)&&file.value("kind","")=="screenshot"){
    const auto lo=number(file,"capture_start_host_ns"),hi=number(file,"capture_end_host_ns");bool selected=false;for(auto range:available)selected|=hi>=range.begin&&lo<range.end;if(!selected)continue;
   }files.push_back(file);
  }r["_report_attachment_files"]=std::move(files);
  if(r.value("_report_log_mode","")=="selection"){
   const auto origin=number(r,"actual_start_host_ns");auto rows=json::array();bool more=false;const auto ranges=report::decode_ranges(analysis.at("ranges"));
   for(auto range:ranges){checkpoint();auto excerpt=query_device_logs(storage.record_path(r)/"attachments",{{"from_ms",(range.begin-origin)/1e6},{"to_ms",(range.end-origin)/1e6}},origin);more|=excerpt.value("has_more",false);
    for(const auto&row:excerpt.at("rows")){const auto at=number(row,"host_time_ns");if(at<range.begin||at>=range.end)continue;if(rows.size()<200)rows.push_back(row);else more=true;}
   }r["_report_log_excerpt"]={{"rows",rows},{"has_more",more},{"time_mapping","host_receipt_unknown_error"},{"selected_ranges",analysis.at("ranges")}};
  }
 };
 std::future<json> pending_a;if(record.contains("_comparison"))pending_a=std::async(std::launch::async,[&,frozen=record["_comparison"]["a_record"]]{return read(frozen);});
 auto b=read(record);record["_report_summary"]=b.at("summary");record["_report_markers"]=b.at("markers");
 attachments(record,b);
 if(record.contains("_comparison")){auto a=pending_a.get();auto&frozen=record["_comparison"]["a_record"];frozen["_report_summary"]=a.at("summary");frozen["_report_markers"]=a.at("markers");attachments(frozen,a);for(const auto&file:frozen.value("_report_attachment_files",json::array()))record["_report_attachment_files"].push_back(file);record["_comparison"]["result"]=report::compare(a,b,record["_comparison"].value("options",json::object()));}
 checkpoint();return record;
}
#endif
