// A prefix is never finalized. Pending frame spans remain available when a
// successor arrives minutes later; only a bounded copy is finished for display.
struct FrameSummaryPrefix {
 std::string key;
 FrameCursor cursor;
 uint64_t watermark=0,cutoff=0;
 std::optional<report::FrameSummary> summary;
};
struct SummaryPrefix {
 SampleAccumulator samples;QualityAccumulator quality;
 uint64_t host=0,sequence=0,watermark=0,cutoff=0;bool unmapped=false;
 explicit SummaryPrefix(uint64_t from,uint64_t to=UINT64_MAX):samples(from,to),quality(from,to){}
};
static bool summary_prefix_safe(const json&s,uint64_t cutoff){
 if(number(s,"host_timestamp_ns")>=cutoff)return false;
 if(number(s,"interval_end_host_ns")>cutoff)return false;
 for(const auto&m:expanded_metrics(s.at("metrics")))if(number(m,"interval_end_host_ns")>cutoff||number(m,"aggregation_end_host_ns")>cutoff)return false;
 static const json empty=json::object();const auto&raw=s.contains("raw")?s["raw"]:empty;
 if(raw.contains("power_observation")&&number(raw["power_observation"],"host_ns")>cutoff)return false;
 for(const auto&e:raw.value("health_events",json::array()))if(number(e,"host_time_ns")>cutoff)return false;
 if(raw.contains("window")&&raw["window"].is_object()&&raw.contains("clock_mapping")){
  if(!raw["clock_mapping"].is_object()||!raw["clock_mapping"].contains("offset_upper_ns")||!raw["clock_mapping"]["offset_upper_ns"].is_string())return false;
  try{auto end=number(raw["window"],"end_ns");auto offset=std::stoll(raw["clock_mapping"].at("offset_upper_ns").get<std::string>());
   if(offset>=0){auto delta=static_cast<uint64_t>(offset);if(end>UINT64_MAX-delta||end+delta>cutoff)return false;}
   else {auto delta=static_cast<uint64_t>(-(offset+1))+1;if(end>delta&&end-delta>cutoff)return false;}
  }catch(const std::exception&){return false;}
 }
 return true;
}
json Storage::read(const std::string&id,size_t offset,size_t limit,std::optional<std::pair<double,double>> interval,const json*frozen_record,std::function<void()> checkpoint) {
 auto r=frozen_record?*frozen_record:record(id);if(r.at("id")!=id)throw Error("frozen_record_mismatch","冻结记录身份不匹配");
 std::string cache_key;if(limit==0&&r.value("lifecycle","")=="ended"){
  cache_key=utf8_path(record_path(r))+"/"+dec(number(r,"actual_start_host_ns"))+"/"+dec(number(r,"end_host_ns"))+"/"+r.value("sealed_data_revision","0")+"/"+r.value("analysis_revision","1")+"/"+r.value("metadata_revision","1")+"/"+r.value("persisted_watermark",json::object()).dump()+"/"+r.value("statistics_thresholds",json::object()).dump()+"/"+(interval?json::array({interval->first,interval->second}).dump():"full");
  if(checkpoint)checkpoint();std::lock_guard lock(summary_cache_mutex_);auto found=summary_cache_.find(cache_key);if(found!=summary_cache_.end()){auto result=found->second;result["record"]=r;project_attachment_manifest(result["record"]);result["record"].erase("marker_overrides");return result;}
 }
Db d(record_path(r)/"session.sqlite");exec(d.p,"BEGIN");{Stmt version(d.p,"PRAGMA user_version");version.step();auto v=sqlite3_column_int(version.p,0);if(v!=1&&v!=2)throw Error("data_version","数据版本不支持");if(r.value("data_schema_version",v)!=v)throw Error("data_version","记录与数据库版本不一致");}
 struct Progress {std::function<void()> checkpoint;std::exception_ptr error;static int invoke(void*data){auto*self=static_cast<Progress*>(data);try{self->checkpoint();return 0;}catch(...){self->error=std::current_exception();return 1;}}};
 Progress progress{checkpoint,{}};if(checkpoint){checkpoint();sqlite3_progress_handler(d.p,2048,Progress::invoke,&progress);}
 struct ResetProgress {sqlite3*db;~ResetProgress(){sqlite3_progress_handler(db,0,nullptr,nullptr);}} reset_progress{d.p};
 try{
 // Control messages are capped at 1 MiB. Raw rows are paginated, never chart payloads.
 limit=std::min<size_t>(limit,200);
 uint64_t lo=0,hi=INT64_MAX;
 if(interval){auto start=number(r,"actual_start_host_ns");if(!std::isfinite(interval->first)||!std::isfinite(interval->second)||interval->first<0||interval->second<=interval->first||interval->second>28800000||start>INT64_MAX-static_cast<uint64_t>(interval->second*1e6))throw Error("invalid_range","分析区间必须是0到8小时内的有限正区间");lo=start+static_cast<uint64_t>(interval->first*1e6);hi=start+static_cast<uint64_t>(interval->second*1e6);}
 const auto summary_hi=std::min(hi,presentation_end(r,host_now_ns())),summary_lo=std::min(summary_hi,std::max(lo,number(r,"actual_start_host_ns")));
 SampleAccumulator summary(summary_lo,summary_hi);json page=json::array();size_t total=0,page_bytes=0;bool page_full=false;
 std::unique_ptr<QualityAccumulator>quality;if(summary_hi>summary_lo)quality=std::make_unique<QualityAccumulator>(summary_lo,summary_hi);
 // Independent collectors can commit a mapped observation after a newer
 // receipt-time event. Statistics and chart pages follow event time; the raw
 // sequence remains unchanged as the durable commit identity.
 auto sample_filter=frozen_record&&r.contains("persisted_watermark")?"sequence<="+dec(number(r["persisted_watermark"],"sequence")):std::string("1");
 auto unmapped=[](const json&s){return s.contains("raw")&&s["raw"].contains("frames")&&!s["raw"].contains("clock_mapping");};
 auto reject_unmapped=[&](bool invalid){if(interval&&invalid)throw Error("unmapped_frame_range","此旧记录没有逐帧时钟映射，只能查看或导出全程；请使用新版重新采集以选择精确区间");};
 if(limit==0&&quality){
  std::unique_lock lock(summary_prefix_mutex_,std::defer_lock);while(!lock.try_lock()){if(checkpoint)checkpoint();std::this_thread::sleep_for(std::chrono::milliseconds(10));}
  // A fixed selection may receive a late successor. Keep its bounded reducer
  // through the last durable receipt, so later polling only inspects new rows.
  const bool fixed=interval&&hi==summary_hi;
  const auto key=utf8_path(record_path(r))+"/"+dec(summary_lo)+"/"+r.value("sealed_data_revision","0")+(fixed?"/fixed/"+dec(summary_hi):"");
  Stmt latest(d.p,("SELECT COALESCE(MAX(sequence),0) FROM samples WHERE "+sample_filter).c_str());latest.step();auto watermark=static_cast<uint64_t>(sqlite3_column_int64(latest.p,0));
  auto found=summary_prefixes_.find(key);std::shared_ptr<SummaryPrefix>seed;
  if(found!=summary_prefixes_.end()&&found->second->watermark<=watermark&&found->second->cutoff<=summary_hi){
   // Independent collectors may insert an older receipt time. Rebuild rather
   // than apply it after the accumulated state. Frozen old watermarks also
   // take the cold path and can never see a newer cache generation.
   auto&old=*found->second;Stmt earlier(d.p,"SELECT 1 FROM samples WHERE sequence>?1 AND sequence<=?2 AND (host_ns<?3 OR (host_ns=?3 AND sequence<=?4)) LIMIT 1");earlier.bind(1,static_cast<int64_t>(old.watermark));earlier.bind(2,static_cast<int64_t>(watermark));earlier.bind(3,static_cast<int64_t>(old.host));earlier.bind(4,static_cast<int64_t>(old.sequence));
   if(earlier.step()!=SQLITE_ROW)seed=std::make_shared<SummaryPrefix>(old);
  }
  if(!seed)seed=std::make_shared<SummaryPrefix>(summary_lo,fixed?summary_hi:UINT64_MAX);
  reject_unmapped(seed->unmapped);
  Stmt q(d.p,("SELECT host_ns,sequence,json FROM samples WHERE "+sample_filter+" AND (host_ns,sequence)>(?1,?2) ORDER BY host_ns,sequence").c_str());q.bind(1,static_cast<int64_t>(seed->host));q.bind(2,static_cast<int64_t>(seed->sequence));
  bool tail=false;size_t scanned=0;
  auto snapshot=[&]{summary=seed->samples;quality=std::make_unique<QualityAccumulator>(seed->quality);if(!fixed){summary.bound_end(summary_hi);quality->bound_end(summary_hi);}};
  while(q.step()==SQLITE_ROW){if(checkpoint&&++scanned%128==0)checkpoint();auto sample=json::parse(q.str(2));reject_unmapped(unmapped(sample));
   if(!tail&&(fixed||summary_prefix_safe(sample,summary_hi))){seed->samples.add(sample);seed->quality.add(sample);seed->host=static_cast<uint64_t>(sqlite3_column_int64(q.p,0));seed->sequence=static_cast<uint64_t>(sqlite3_column_int64(q.p,1));seed->unmapped=seed->unmapped||unmapped(sample);}
   else {if(!tail){snapshot();tail=true;}summary.add(sample);quality->add(sample);}
  }
  if(!tail)snapshot();if(checkpoint)checkpoint();seed->watermark=watermark;seed->cutoff=summary_hi;
  if(found==summary_prefixes_.end()&&summary_prefixes_.size()>=4)summary_prefixes_.erase(summary_prefixes_.begin());summary_prefixes_[key]=std::move(seed);
  Stmt count(d.p,("SELECT COUNT(*) FROM samples WHERE "+sample_filter+" AND host_ns>=?1 AND host_ns<?2").c_str());count.bind(1,static_cast<int64_t>(lo));count.bind(2,static_cast<int64_t>(hi));count.step();total=static_cast<size_t>(sqlite3_column_int64(count.p,0));
 }else{
  Stmt q(d.p,("SELECT json FROM samples WHERE "+sample_filter+" ORDER BY host_ns,sequence").c_str());
  size_t scanned=0;while(q.step()==SQLITE_ROW){if(checkpoint&&++scanned%128==0)checkpoint();auto encoded=q.str(0);auto sample=json::parse(encoded);reject_unmapped(unmapped(sample));summary.add(sample);if(quality)quality->add(sample);auto time=number(sample,"host_timestamp_ns");if(time<lo||time>=hi)continue;if(total>=offset&&page.size()<limit&&!page_full){if(encoded.size()>384*1024&&page.empty())throw Error("sample_payload_too_large","单条原始采样超过查询消息预算，请通过数据包导出读取原始数据");if(page_bytes+encoded.size()+1>384*1024)page_full=true;else{page_bytes+=encoded.size()+1;page.push_back(std::move(sample));}}total++;}
 }
 // Include a Label that starts before the requested range and overlaps it.
 json markers=read_scene_labels(d.p,r,number(r,"end_host_ns",host_now_ns()));
 for(auto it=markers.begin();it!=markers.end();){
  const auto begin=number(*it,"host_time_ns");
  const auto end=number(*it,"end_host_ns");
  if(begin>=hi||end<lo||(end==lo&&begin!=end))it=markers.erase(it);else ++it;
 }
 auto result_summary=summary.finish(r);
 result_summary["presentation_delay_ms"]=r.value("lifecycle","ended")=="ended"?0:presentation_delay_ns/1000000;
 result_summary["confirmed_through_ms"]=(summary_hi-number(r,"actual_start_host_ns"))/1e6;
#include "storage_frame_summary.inc"
 if(quality){auto qualities=quality->finish(r);for(auto it=qualities.begin();it!=qualities.end();++it)if(result_summary["metrics"].contains(it.key())){auto&metric=result_summary["metrics"][it.key()];if(power_metric(it.key())){metric["quality"]=json::object();for(auto key:{"coverage","effective_time_ns","applicable_time_ns","unknown_time_ns","supply_excluded_time_ns","selected_time_ns","coverage_policy"})metric["quality"][key]=metric[key];metric["quality"]["valid_sample_count"]=metric["count"];metric["quality"]["unknown_loss"]=metric["unknown_time_ns"]!="0";metric["quality"]["clock_mapping_valid"]=metric["count"].get<uint64_t>()>0;continue;}metric["quality"]=it.value();metric["quality"]["valid_sample_count"]=metric.value("count",0);for(auto key:{"coverage","effective_time_ns","applicable_time_ns","unknown_time_ns","not_applicable_time_ns","missing_time_ns","unknown_loss","clock_mapping_valid"})if(it.value().contains(key))metric[key]=it.value().at(key);if(it.value().contains("value_mean")){metric["mean"]=it.value()["value_mean"];metric["aggregation_weight"]=it.value()["value_weight"];}metric["coverage_policy"]="applicability-v1.3";}}
 apply_unavailable_metrics(result_summary,r);
 result_summary["threshold_results"]=evaluate_statistics_thresholds(result_summary,r.value("statistics_thresholds",json::object()));
 json result={{"record",r},{"samples",std::move(page)},{"markers",std::move(markers)},{"summary",result_summary},{"total_samples",total}};
 // Resolved names/colors are already in markers; the durable overlay is not a
 // second UI representation and can exceed the read budget for 1,000 Labels.
 project_attachment_manifest(result["record"]);result["record"].erase("marker_overrides");
 while(result.dump().size()>512*1024&&!result["samples"].empty())result["samples"].erase(result["samples"].end()-1);
 if(result.dump().size()>512*1024||(limit&&offset<total&&result["samples"].empty()))throw Error("record_payload_too_large","记录元数据或场景标记超过查询预算，请缩小区间或导出数据包");
 result["next_offset"]=offset+result["samples"].size();result["has_more"]=offset+result["samples"].size()<total;result["page_budget_bytes"]=512*1024;result["interval"]=interval?json{{"from_ms",interval->first},{"to_ms",interval->second}}:json(nullptr);if(!cache_key.empty()){auto entry=result;entry.erase("record");if(entry.dump().size()<=384*1024){std::lock_guard lock(summary_cache_mutex_);while(summary_cache_.size()>=8)summary_cache_.erase(summary_cache_.begin());summary_cache_[cache_key]=std::move(entry);}}return result;
 }catch(...){if(progress.error)std::rethrow_exception(progress.error);throw;}
}
