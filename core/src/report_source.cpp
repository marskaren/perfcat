#include "perfcat/report_source.hpp"
#include "perfcat/scene_labels.hpp"
#include "report_frames_sql.hpp"

namespace perfcat::report {
namespace {
struct Database{sqlite3*p{};explicit Database(const fs::path&path){if(sqlite3_open_v2(utf8_path(path).c_str(),&p,SQLITE_OPEN_READONLY,nullptr)!=SQLITE_OK)throw Error("report_source","无法读取报告源记录");sqlite3_busy_timeout(p,1000);if(sqlite3_exec(p,"PRAGMA temp_store=MEMORY;PRAGMA cache_size=-32768;PRAGMA mmap_size=1073741824;",nullptr,nullptr,nullptr)!=SQLITE_OK)throw Error("report_source","无法初始化只读分析缓存");}~Database(){sqlite3_close(p);}};
struct Query{sqlite3_stmt*p{};sqlite3*db;Query(sqlite3*d,const std::string&sql):db(d){if(sqlite3_prepare_v2(d,sql.c_str(),-1,&p,nullptr)!=SQLITE_OK)throw Error("report_source",sqlite3_errmsg(d));}~Query(){sqlite3_finalize(p);}bool next(){auto rc=sqlite3_step(p);if(rc==SQLITE_ROW)return true;if(rc!=SQLITE_DONE)throw Error("report_source",sqlite3_errmsg(db));return false;}std::string text(int i){auto s=sqlite3_column_text(p,i);return s?reinterpret_cast<const char*>(s):"";}};
}
std::shared_ptr<Dataset> read_source(const fs::path&path,const json&r,std::function<void()>checkpoint){
 if(r.value("lifecycle","")!="ended")throw Error("record_unsealed","报告只读取已结束记录");
 Database db(path);struct Progress{std::function<void()>check;std::exception_ptr error;static int run(void*p){auto&s=*static_cast<Progress*>(p);try{s.check();return 0;}catch(...){s.error=std::current_exception();return 1;}}}progress{checkpoint,{}};
 if(checkpoint)sqlite3_progress_handler(db.p,2048,Progress::run,&progress);
 try{
  if(checkpoint)checkpoint();Query meta(db.p,"SELECT json FROM metadata WHERE id=1");if(!meta.next())throw Error("report_source","缺少封存元数据");auto actual=json::parse(meta.text(0));for(auto key:{"id","sealed_data_revision"})if(actual.at(key)!=r.at(key))throw Error("source_changed","源记录与冻结数据修订不一致");
  auto data=std::make_shared<Dataset>();const auto start=number(r,"actual_start_host_ns"),end=number(r,"end_host_ns");
  auto labels=json::array();Query marks(db.p,"SELECT json FROM markers WHERE COALESCE(json_extract(json,'$.kind'),'scene')='scene' ORDER BY host_ns,rowid");
  while(marks.next()){
   auto label=json::parse(marks.text(0));if(number(label,"host_time_ns")>end)continue;if(labels.size()>=1000)throw Failure("label_budget","最多1000个Label");
   if(r.contains("marker_overrides")&&r["marker_overrides"].contains(label.at("id"))){const auto&overlay=r["marker_overrides"][label.at("id").get<std::string>()];for(auto key:{"name","color","note"})if(overlay.contains(key))label[key]=overlay[key];}
   label["color"]=label_color(label,labels.size()+1);labels.push_back(std::move(label));
  }
  for(size_t i=0;i<labels.size();i++){auto lo=std::clamp(number(labels[i],"host_time_ns"),start,end),hi=i+1<labels.size()?std::clamp(number(labels[i+1],"host_time_ns"),lo,end):end;labels[i]["range"]=json::array({dec(lo),dec(hi)});}
  auto record=r;for(auto it=record.begin();it!=record.end();)if(it.key().starts_with("_report_")||it.key().starts_with("_comparison")||it.key()=="data_path"||it.key()=="marker_overrides")it=record.erase(it);else ++it;
  data->metadata={{"format",analysis_version},{"schema","report-columns-v1"},{"record",record},{"record_ref",{{"id",r.at("id")},{"sealed_data_revision",r.value("sealed_data_revision","0")},{"analysis_revision",r.value("analysis_revision","1")},{"metadata_revision",r.value("metadata_revision","1")}}},{"title",r.value("name","PerfCat")},{"record_range",json::array({dec(start),dec(end)})},{"available_ranges",json::array({json::array({dec(start),dec(end)})})},{"labels",labels}};
  if(r.contains("_report_interval")&&!r["_report_interval"].is_null()){
   const auto&i=r["_report_interval"];double lo=i.at("from_ms").get<double>(),hi=i.at("to_ms").get<double>();
   if(!std::isfinite(lo)||!std::isfinite(hi)||lo<0||hi<=lo||hi>double(end-start)/1e6)throw Failure("invalid_range","报告范围超出记录");data->metadata["available_ranges"]=json::array({json::array({dec(start+uint64_t(lo*1e6)),dec(start+uint64_t(hi*1e6))})});
  }
  auto initial=r.value("_report_selection",json{{"selection_version",1},{"record_ref",data->metadata["record_ref"]},{"mode","all"}});
  const auto chosen=resolve(data->metadata,initial);if(r.value("_report_selected_only",false))data->metadata["available_ranges"]=encode(chosen.ranges);
  data->metadata["context_only_ranges"]=encode(subtract(Ranges{{start,end}},decode_ranges(data->metadata.at("available_ranges"))));
  data->metadata["context_policy"]="outside-available-ranges-explanation-only";
  data->metadata["initial_selection"]=initial;
  data->metadata["attachments"]=r.value("_report_attachment_files",json::array());
  const auto filter=r.contains("persisted_watermark")?"sequence<="+dec(number(r["persisted_watermark"],"sequence")):std::string("1");
  bool sample_host=false;{Query columns(db.p,"PRAGMA table_info(samples)");while(columns.next())if(columns.text(1)=="host_ns")sample_host=true;}
  Query events(db.p,"SELECT json FROM samples WHERE "+filter+" ORDER BY "+(sample_host?std::string("host_ns"):std::string("CAST(json_extract(json,'$.host_timestamp_ns') AS INTEGER)"))+",sequence");data->event_offsets.push_back(0);size_t count=0;
  while(events.next()){if(checkpoint&&++count%32==0)checkpoint();data->append_event(json::parse(events.text(0)));}
  const auto available=decode_ranges(data->metadata["available_ranges"]);FrameCapabilities caps;
  data->metadata["has_frames"]=read_report_frames(db.p,r,[&](const FrameFact&frame){const auto begin=frame.interval<=frame.host?frame.host-frame.interval:frame.host;const bool mapped=std::any_of(available.begin(),available.end(),[&](auto range){return frame.lower<range.end&&frame.upper>=range.begin;});if(contains(available,frame.host)||overlap(available,begin,frame.host)||mapped)data->frames.append(frame);},caps,checkpoint);
  data->metadata["frame_capabilities"]={{"mapped",caps.mapped},{"validity",caps.validity},{"budget",caps.budget},{"system",caps.system},{"tool",caps.tool}};
  data->validate();if(checkpoint)checkpoint();return data;
 }catch(...){if(progress.error)std::rethrow_exception(progress.error);throw;}
}
}
