#include "storage_frame_cache.inc"
#include "storage_collection_events.inc"
// Charts are bounded projections, never an input to the statistics pipeline.
json Storage::timeline(const json&r,const json&p,std::function<void()> checkpoint){
 auto origin=number(r,"actual_start_host_ns"),end=presentation_end(r,host_now_ns());
 double duration=end>origin?(end-origin)/1e6:0;
 double from=p.value("from_ms",0.0),to=p.value("to_ms",duration);
 if(!std::isfinite(from)||!std::isfinite(to)||from<0||to<=from||to>28800000)throw Error("invalid_range","查看范围须为0到8小时内的正区间");
 from=std::min(from,duration);to=std::min(to,duration);
 auto ids=p.value("metric_ids",r.at("selected_metrics")).get<std::vector<std::string>>();
 if(ids.size()>16)throw Error("timeline_metrics","每次最多查询16条曲线");
 size_t budget=std::clamp<size_t>(p.value("max_points",1000U),16,2000);
 budget=std::min<size_t>(budget,10000/std::max<size_t>(1,ids.size()));
 size_t buckets=std::max<size_t>(1,budget/9);
 struct Point {double first;json second;size_t run;double last_gap;};
 struct Cell {std::vector<Point> values;};
 std::map<std::string,std::map<size_t,Cell>> cells;
 std::map<std::string,std::pair<size_t,double>> continuity;
 auto add=[&](const std::string&id,double ms,json value){
  if(to<=from||ms<from||ms>to)return;
  auto bucket=std::min(buckets-1,static_cast<size_t>((ms-from)/std::max(1.0,to-from)*buckets));auto&v=cells[id][bucket].values;
  auto&context=continuity[id];if(value.is_null()){++context.first;context.second=ms;}
  v.push_back({ms,std::move(value),context.first,context.second});
  if(v.size()>8){ // Keep chronological endpoints, extrema and a real missing observation.
   auto first=v.front(),last=v.back();std::vector<Point> kept{first};
   auto numeric=[](const auto&a){return a.second.is_number();};
   auto min=v.end(),max=v.end(),gap=v.end();
   for(auto i=v.begin();i!=v.end();++i){if(!numeric(*i)){gap=i;continue;}if(min==v.end()||i->second.template get<double>()<min->second.template get<double>())min=i;if(max==v.end()||i->second.template get<double>()>max->second.template get<double>())max=i;}
   if(min!=v.end())kept.push_back(*min);if(max!=v.end())kept.push_back(*max);if(gap!=v.end())kept.push_back(*gap);kept.push_back(last);v=std::move(kept);
  }
 };
 Db d(record_path(r)/"session.sqlite");exec(d.p,"BEGIN");
 auto lo=origin+static_cast<uint64_t>(from*1e6),hi=origin+static_cast<uint64_t>(to*1e6);
 auto watermark=r.value("persisted_watermark",json::object());
 uint64_t sequence=number(watermark,"sequence",UINT64_MAX);
 {Stmt table(d.p,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='committed_watermark'");if(table.step()==SQLITE_ROW){Stmt q(d.p,"SELECT sequence FROM committed_watermark WHERE id=1");if(q.step()==SQLITE_ROW)sequence=std::min(sequence,static_cast<uint64_t>(sqlite3_column_int64(q.p,0)));}}

 auto emit=[&](const std::string&id,uint64_t at,std::optional<double>value){add(id,(at-origin)/1e6,value?json(*value):json(nullptr));};
 std::set<std::string>projected;
 {
  std::unique_lock lock(frame_cache_mutex_,std::defer_lock);while(!lock.try_lock()){if(checkpoint)checkpoint();std::this_thread::sleep_for(std::chrono::milliseconds(10));}
  if(!frame_cache_)frame_cache_=std::make_shared<FrameBucketCache>();
  auto identity=utf8_path(record_path(r))+"/"+dec(origin)+"/"+r.value("sealed_data_revision","0")+"/"+(device_frame_time(r)?"device":"context");
  projected=cached_frame_buckets(*frame_cache_,d.p,identity,origin,lo,hi,sequence,ids,emit,checkpoint,device_frame_time(r));
 }
 if(std::find(ids.begin(),ids.end(),"frame_interval")!=ids.end()){
  auto interval=project_frames(d.p,origin,lo,hi,sequence,{"frame_interval"},emit,checkpoint,device_frame_time(r));projected.insert(interval.begin(),interval.end());
 }
#include "storage_timeline_index.inc"
 json series=json::object(),gaps=json::array();
 for(auto&id:ids){series[id]=json::array();std::optional<Point> previous;for(auto&[bucket,cell]:cells[id]){
   auto&values=cell.values;std::sort(values.begin(),values.end(),[](auto&a,auto&b){return a.first<b.first;});
   if(values.size()>5){auto first=values.front(),last=values.back();auto min=values.end(),max=values.end(),gap=values.end();for(auto i=values.begin();i!=values.end();++i){if(i->second.is_null()){gap=i;continue;}if(min==values.end()||i->second.get<double>()<min->second.get<double>())min=i;if(max==values.end()||i->second.get<double>()>max->second.get<double>())max=i;}std::vector<Point> out{first,last};if(min!=values.end())out.push_back(*min);if(max!=values.end())out.push_back(*max);if(gap!=values.end())out.push_back(*gap);values=std::move(out);std::sort(values.begin(),values.end(),[](auto&a,auto&b){return a.first<b.first;});}
   for(auto&point:values){auto ms=point.first;auto&value=point.second;if(previous&&previous->first==ms&&previous->second==value)continue;
    // An extrema projection can omit several missing samples in one bucket.
    // Keep the original continuity identity and insert a real missing instant
    // before joining retained numeric observations from different runs.
    if(previous&&previous->second.is_number()&&value.is_number()&&previous->run!=point.run){series[id].push_back(json::array({point.last_gap/1000,nullptr}));if(gaps.size()<1000)gaps.push_back({{"metric_id",id},{"at_ms",point.last_gap}});}
    series[id].push_back(json::array({ms/1000,value}));if(value.is_null()&&gaps.size()<1000)gaps.push_back({{"metric_id",id},{"at_ms",ms}});previous=point;}
  }}
 // Labels use the control timeline, even while metric presentation trails it.
 auto labels=read_scene_labels(d.p,r,number(r,"end_host_ns",host_now_ns()));
 json events=json::array();
 auto collection=collection_timeline(index.p,origin,end,lo,hi,sequence,r.at("selected_metrics"),checkpoint);
 json result={{"series",series},{"gaps",gaps},{"events",events},{"labels",labels},{"actual_range",{{"from_ms",from},{"to_ms",to}}},{"resolution_ms",(to-from)/buckets},{"query_id",p.value("query_id","")},{"source_revisions",{{"sealed_data_revision",r.value("sealed_data_revision","0")},{"analysis_revision",r.value("analysis_revision","1")},{"metadata_revision",r.value("metadata_revision","1")},{"watermark",dec(sequence)}}},{"max_points",budget},{"statistics_source",false}};
 result["presentation_delay_ms"]=r.value("lifecycle","ended")=="ended"?0:presentation_delay_ns/1000000;
 result["origin_host_ns"]=dec(origin);result["duration_ms"]=number(r,"end_host_ns",end)>origin?(number(r,"end_host_ns",end)-origin)/1e6:0;
 result["projection_algorithm"]=device_frame_time(r)?"closed-frames-device-v2":"closed-frames-v1";
 result["collection_events"]=collection["events"];result["collection_events_truncated"]=collection["truncated"];
 if(result.dump().size()>640*1024)throw Error("timeline_budget","曲线响应超过预算，请减少显示指标或缩小范围");return result;
}

