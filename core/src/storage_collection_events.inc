// Rebuildable explanations of source interruptions. Only recorded failures
// after a valid observation open a gap; warm-up and on-demand scenes do not.
struct CollectionObservation {bool available;std::string reason;uint64_t at;};
static std::string collection_reason(std::string reason){
 if(reason.find("device '")!=std::string::npos&&reason.find("not found")!=std::string::npos)return "ADB 暂时找不到设备";
 if(reason.empty())return "采集来源暂不可用";
 // Keep a bounded, valid UTF-8 prefix of the recorded explanation.
 if(reason.size()>600){size_t end=600;while(end&&(static_cast<unsigned char>(reason[end])&0xc0)==0x80)--end;reason.resize(end);}
 return reason;
}
static void index_collection_observations(sqlite3*index,const json&sample,std::map<std::string,CollectionObservation>&states){
 auto at=number(sample,"host_timestamp_ns"),sequence=number(sample,"sequence");const auto&raw=sample.value("raw",json::object());
 for(auto it=sample.at("metrics").begin();it!=sample.at("metrics").end();++it){
  const auto&m=it.value();auto health=m.value("health","");
  // Frame TTL expiry describes receipt latency, not a proven break in device
  // frame history. The projected curve already keeps unconfirmed tails empty.
  // Only an actual source error belongs in the interruption annotations.
  if(frame_metric(it.key())&&raw.contains("health_events")&&std::any_of(raw["health_events"].begin(),raw["health_events"].end(),[&](const json&e){return e.value("metric_id","")==it.key()&&e.value("inferred",false);}))continue;
  bool available=health=="valid"&&m.value("fresh_observation",true)&&(!m.value("value",json(nullptr)).is_null()||!m.value("details",json::array()).empty()||m.value("source_query_healthy",false));
  bool failed=health=="unknown"||health=="failed"||health=="stale"||health=="permission_denied"||m.value("display_status","")=="source_invalid";
  auto old=states.find(it.key());if(!available&&(!failed||old==states.end()))continue;
  auto reason=available?std::string():collection_reason(m.value("reason",raw.value("reason","")));
  auto observed=available?number(m,"observation_host_lower_ns",at):at;
  if(old!=states.end()&&(observed<old->second.at||(old->second.available==available&&old->second.reason==reason)))continue;
  Stmt insert(index,"INSERT OR REPLACE INTO collection_changes(sequence,metric_id,host_ns,available,reason) VALUES(?1,?2,?3,?4,?5)");
  insert.bind(1,static_cast<int64_t>(sequence));insert.bind(2,it.key());insert.bind(3,static_cast<int64_t>(observed));insert.bind(4,static_cast<int64_t>(available));insert.bind(5,reason);insert.step();
  states.insert_or_assign(it.key(),CollectionObservation{available,reason,observed});
 }
}
static json collection_timeline(sqlite3*index,uint64_t origin,uint64_t end,uint64_t lo,uint64_t hi,uint64_t watermark,const json&selected,const std::function<void()>&checkpoint){
 struct Span {uint64_t from,to;bool open;std::set<std::string>metrics,reasons;};
 std::set<std::string>wanted;for(auto&id:selected)wanted.insert(id.get<std::string>());
 std::map<std::string,Span>pending;std::vector<Span>spans;
 Stmt changes(index,"SELECT metric_id,host_ns,available,reason FROM collection_changes WHERE sequence<=?1 ORDER BY sequence,metric_id");changes.bind(1,static_cast<int64_t>(std::min<uint64_t>(watermark,INT64_MAX)));size_t ticks=0;
 while(changes.step()==SQLITE_ROW){
  if(checkpoint&&++ticks%128==0)checkpoint();auto id=changes.str(0);if(!wanted.contains(id))continue;
  auto at=static_cast<uint64_t>(sqlite3_column_int64(changes.p,1));if(at>end)continue;auto gap=pending.find(id);
  if(sqlite3_column_int(changes.p,2)){
   if(gap!=pending.end()&&at>=gap->second.from){gap->second.to=at;gap->second.open=false;spans.push_back(std::move(gap->second));pending.erase(gap);}
  }else if(gap==pending.end())pending.emplace(id,Span{std::max(origin,at),end,true,{id},{changes.str(3)}});
  else gap->second.reasons.insert(changes.str(3));
 }
 for(auto&[id,span]:pending)spans.push_back(std::move(span));
 std::sort(spans.begin(),spans.end(),[](const auto&a,const auto&b){return a.from<b.from;});
 std::vector<Span>merged;for(auto&span:spans){
  if(span.to<lo||span.from>hi)continue;
  if(!merged.empty()&&span.from<=merged.back().to){auto&last=merged.back();last.to=std::max(last.to,span.to);last.open|=span.open;last.metrics.insert(span.metrics.begin(),span.metrics.end());last.reasons.insert(span.reasons.begin(),span.reasons.end());}
  else merged.push_back(std::move(span));
 }
 json events=json::array();size_t first=merged.size()>100?merged.size()-100:0;
 for(size_t i=first;i<merged.size();++i){auto&s=merged[i];std::string reason;for(auto&text:s.reasons){if(reason.size()>1800)break;if(!reason.empty())reason+="；";reason+=text;}
  events.push_back({{"id","collection-"+dec(s.from)},{"from_ms",(s.from-origin)/1e6},{"to_ms",s.open?json(nullptr):json((s.to-origin)/1e6)},{"status",s.open?"interrupted":"recovered"},{"reason",reason},{"recovery_reason",s.open?"":"已重新取得有效采样"},{"metric_ids",s.metrics}});
 }
 return {{"events",events},{"truncated",first>0}};
}
