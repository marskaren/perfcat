#include "perfcat/report_index.hpp"
#include "perfcat/report_projection.hpp"
#include "perfcat/frame_metrics.hpp"
#include <cstring>
#include <map>
#include <set>

namespace perfcat::report {
namespace {
json packet(const Dataset&data,size_t i){if(i+1>=data.event_offsets.size())throw Failure("index_packet","资源索引目录越界");return json::parse(data.event_utf8.begin()+data.event_offsets[i],data.event_utf8.begin()+data.event_offsets[i+1]);}
void validate_cached_result(const json&value){
 if(!value.is_object()||!value.contains("summary")||!value["summary"].is_object()||!value["summary"].contains("metrics")||!value["summary"]["metrics"].is_object()||!value.contains("metric_status")||!value["metric_status"].is_object()||!value.contains("condition_distribution")||!value["condition_distribution"].is_array())throw Failure("index_cache_result","初始结果字段损坏");
 for(const auto&metric:value["summary"]["metrics"]){if(!metric.is_object())throw Failure("index_cache_result","指标结果字段损坏");for(const auto&key:{"mean","min","max","count","coverage"})if(metric.contains(key)&&!metric[key].is_null()&&!metric[key].is_number())throw Failure("index_cache_result","指标结果数值类型错误");}
 for(const auto&status:value["metric_status"])if(!status.is_object()||(status.contains("reasons")&&!status["reasons"].is_array()))throw Failure("index_cache_result","指标状态字段损坏");
 for(const auto&row:value["condition_distribution"]){if(!row.is_object()||!row.contains("conditions")||!row["conditions"].is_object())throw Failure("index_cache_result","条件分布字段损坏");decode_ranges(json::array({row.at("range")}));integer(row.at("duration_ns"));}
}
struct Totals {
 uint64_t count{},first_count=UINT64_MAX,first_numeric=UINT64_MAX,last_order{},details_order{},details_at{};
 std::optional<double>minimum,maximum;double sum{},weight{};json last=nullptr,details=json::array();std::string health;
 uint64_t effective{},applicable{},missing{},unknown{},excluded{},flags{};double quality_sum{},quality_weight{};
};
struct Atom {Range range;uint64_t rows{};std::map<std::string,Totals>metrics;};
struct Builder:SampleObserver,QualityObserver {
 std::vector<Atom>atoms;json exclusions=json::array();uint64_t order{};
 explicit Builder(const json&metadata){
  auto available=decode_ranges(metadata.at("available_ranges"));std::set<uint64_t>cuts;for(auto r:available){cuts.insert(r.begin);cuts.insert(r.end);}
  for(const auto&label:metadata.at("labels"))for(const auto&t:label.at("range"))cuts.insert(integer(t));
  std::vector<uint64_t>ordered(cuts.begin(),cuts.end());for(size_t i=1;i<ordered.size();i++)if(encloses(available,ordered[i-1],ordered[i]))atoms.push_back({{ordered[i-1],ordered[i]}});
 }
 auto atom_at(uint64_t at){auto found=std::upper_bound(atoms.begin(),atoms.end(),at,[](auto t,const auto&a){return t<a.range.begin;});if(found==atoms.begin()||at>=std::prev(found)->range.end)return atoms.end();return std::prev(found);}
 template<class F>void overlap_atoms(uint64_t lo,uint64_t hi,F fn){auto it=std::lower_bound(atoms.begin(),atoms.end(),lo,[](const auto&a,auto t){return a.range.end<=t;});for(;it!=atoms.end()&&it->range.begin<hi;++it){auto begin=std::max(lo,it->range.begin),end=std::min(hi,it->range.end);if(end>begin)fn(*it,begin,end);}}
 void row(uint64_t at)override{++order;if(auto found=atom_at(at);found!=atoms.end())++found->rows;}
 void observation(const std::string&id,uint64_t at,const json&metric)override{if(auto found=atom_at(at);found!=atoms.end()){auto&m=found->metrics[id];m.last_order=order;m.last=metric.value("value",json(nullptr));m.health=metric.value("health","unknown");}}
 void count(const std::string&id,uint64_t at,std::optional<double>value)override{if(auto found=atom_at(at);found!=atoms.end()){auto&m=found->metrics[id];++m.count;m.first_count=std::min(m.first_count,order);if(value){m.first_numeric=std::min(m.first_numeric,order);m.minimum=m.minimum?std::min(*m.minimum,*value):*value;m.maximum=m.maximum?std::max(*m.maximum,*value):*value;}}}
 void weight(const std::string&id,uint64_t lo,uint64_t hi,double value,double weight)override{if(hi<=lo)return;overlap_atoms(lo,hi,[&](Atom&a,uint64_t b,uint64_t e){auto&m=a.metrics[id];const auto partial=weight*double(e-b)/double(hi-lo);m.sum+=value*partial;m.weight+=partial;});}
 void details(const std::string&id,uint64_t at,const json&value)override{if(auto found=atom_at(at);found!=atoms.end()){auto&m=found->metrics[id];m.details_order=order;m.details_at=at;m.details=value;}}
 void span(const std::string&id,uint64_t lo,uint64_t hi,uint64_t effective,uint64_t applicable,uint64_t missing,uint64_t unknown,uint64_t excluded,bool loss,const json&clock,std::optional<double>value,const json&excluded_rows)override{
  const auto length=hi-lo;for(auto n:{effective,applicable,missing,unknown,excluded})if(n&&n!=length)throw Failure("index_fractional_quality","质量区间没有拆分到完整事实，不能建立索引");
  overlap_atoms(lo,hi,[&](Atom&a,uint64_t b,uint64_t e){auto&m=a.metrics[id];auto n=e-b;m.effective+=effective?n:0;m.applicable+=applicable?n:0;m.missing+=missing?n:0;m.unknown+=unknown?n:0;m.excluded+=excluded?n:0;if(loss)m.flags|=1;if(applicable&&clock==false)m.flags|=2;if(applicable&&clock.is_null())m.flags|=4;if(value&&effective){m.quality_sum+=*value*double(n)/1e9;m.quality_weight+=double(n)/1e9;}});
  for(auto item:excluded_rows){item["start_ns"]=std::to_string(lo);item["end_ns"]=std::to_string(hi);exclusions.push_back({id,item});}
 }
};
std::span<const uint64_t> times_for(const Dataset&data,const json&event){if(event.contains("raw")&&event["raw"].contains("report_presentations")){const auto&index=event["raw"]["report_presentations"];return std::span(data.presentations).subspan(index.at("offset").get<size_t>(),index.at("count").get<size_t>());}return {};}
json encode_total(size_t id,const Totals&m){return json::array({id,m.count,m.minimum?json(*m.minimum):json(nullptr),m.maximum?json(*m.maximum):json(nullptr),m.first_count==UINT64_MAX?json(nullptr):json(m.first_count),m.first_numeric==UINT64_MAX?json(nullptr):json(m.first_numeric),m.sum,m.weight,m.last_order,m.last,m.health,m.details_order,m.details,std::to_string(m.details_at),m.effective,m.applicable,m.missing,m.unknown,m.excluded,m.flags,m.quality_sum,m.quality_weight});}
void add_packet(std::vector<char>&bytes,std::vector<uint32_t>&offsets,const char*data,size_t size){if(!size||size>1024*1024||bytes.size()+size>UINT32_MAX)throw Failure("index_packet_budget","资源索引单块超过预算");bytes.insert(bytes.end(),data,data+size);offsets.push_back(static_cast<uint32_t>(bytes.size()));}
void add_packet(std::vector<char>&bytes,std::vector<uint32_t>&offsets,const json&value){const auto text=value.dump();add_packet(bytes,offsets,text.data(),text.size());}
}
const json& index_header(const Dataset&data){if(data.metadata.value("resource_index_version",0)!=1)throw Failure("resource_index_version","不支持的资源索引版本");if(data.resource_header.is_null()){data.resource_header=packet(data,0);data.resource_atoms.clear();for(const auto&r:data.resource_header.at("atoms"))data.resource_atoms.push_back({integer(r.at(0)),integer(r.at(1))});}if(data.resource_header.value("version",0)!=1)throw Failure("resource_index_version","资源索引头版本不匹配");return data.resource_header;}
json validated_row_metrics(const Dataset&data,size_t packet_index){
 auto value=packet(data,packet_index);validate_cached_result(value);auto metrics=json::object();
 for(const auto&[id,metric]:value["summary"]["metrics"].items())for(const auto&[stat,cell]:metric.items())if(cell.is_number()||cell.is_null())metrics[id][stat]=cell;
 return metrics;
}
void validate_resource_index(const Dataset&data,bool cached_results){
 const auto header=index_header(data);const auto ids=header.at("metric_ids").get<std::vector<std::string>>();if(ids.size()>1024||std::set<std::string>(ids.begin(),ids.end()).size()!=ids.size())throw Failure("index_metrics","资源索引指标无效");
 const auto atoms=header.at("atoms");if(!atoms.is_array()||atoms.size()>4096)throw Failure("index_atoms","资源索引区间数量无效");Ranges ranges;for(const auto&r:atoms){auto bounds=decode_ranges(json::array({r}));if(bounds.size()!=1||(!ranges.empty()&&bounds[0].begin<ranges.back().end))throw Failure("index_atoms","资源索引原子区间重叠或为空");ranges.push_back(bounds[0]);}
 if(normalize(ranges)!=decode_ranges(data.metadata.at("available_ranges")))throw Failure("index_coverage","资源索引未覆盖可用并集");
 std::set<uint64_t>boundaries;for(auto r:ranges){boundaries.insert(r.begin);boundaries.insert(r.end);}
 for(const auto&l:data.metadata.at("labels"))for(const auto&t:l.at("range")){auto at=integer(t);if(contains(normalize(ranges),at)&&!boundaries.contains(at))throw Failure("index_label_boundary","Label边界与资源索引不一致");}
 const auto frames=header.at("frame_first").get<size_t>(),frame_count=header.at("frame_count").get<size_t>(),exclusions=header.at("exclusion_first").get<size_t>(),exclusion_count=header.at("exclusion_packets").get<size_t>(),points=header.at("point_first").get<size_t>(),point_count=header.at("point_packets").get<size_t>();
 const auto cached=header.value("cached_results",json::object());
 if(cached.size()>1002||frames!=1+atoms.size()||exclusions!=frames+frame_count||points!=exclusions+exclusion_count||points+point_count+cached.size()+1!=data.event_offsets.size())throw Failure("index_directory","资源索引分区目录无效");
 std::set<size_t>cache_positions;for(const auto&[hash,index]:cached.items()){const auto p=index.get<size_t>();if(hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=std::string::npos||p<points+point_count||p>=data.event_offsets.size()-1||!cache_positions.insert(p).second)throw Failure("index_cache_directory","初始结果索引无效");if(cached_results)validate_cached_result(packet(data,p));}
 if(header.at("point_reasons").size()>65536)throw Failure("index_reasons","资源投影原因过多");
 for(size_t i=points;i<points+point_count;i++){const auto size=data.event_offsets[i+1]-data.event_offsets[i];if(size%24)throw Failure("index_points","资源投影事实长度无效");for(size_t offset=data.event_offsets[i];offset<data.event_offsets[i+1];offset+=24){uint32_t metric,reason;double value;std::memcpy(&value,data.event_utf8.data()+offset+8,8);std::memcpy(&metric,data.event_utf8.data()+offset+16,4);std::memcpy(&reason,data.event_utf8.data()+offset+20,4);if(metric>=ids.size()||reason>header.at("point_reasons").size()||(!reason&&!std::isfinite(value)))throw Failure("index_point","资源投影指标、原因或数值非法");}}
}
void build_resource_index(Dataset&data,std::function<void()>checkpoint){
 for(const auto&id:data.metadata.at("record").at("selected_metrics"))if(power_metric(id.get<std::string>()))return; // Energy requires raw adjacent endpoints, never the TTL index.
 if(data.metadata.contains("resource_index_version"))return;
 const auto&record=data.metadata.at("record");Builder builder(data.metadata);SampleAccumulator samples(integer(record.at("actual_start_host_ns")),integer(record.at("end_host_ns")));QualityAccumulator quality(integer(record.at("actual_start_host_ns")),integer(record.at("end_host_ns")));samples.observe(&builder);quality.observe(&builder);
 std::vector<char>frame_events;uint64_t clock_error=0;bool mapped_fps=false;
 for(size_t i=0;i+1<data.event_offsets.size();i++){if(checkpoint&&i%32==0)checkpoint();auto event=data.event(i,false);samples.add(event,times_for(data,event));quality.add(event);if(event.at("metrics").contains("fps")&&event.contains("raw")&&event["raw"].contains("window")&&!event["raw"]["window"].is_null()){
  const auto&raw=event["raw"];if(raw.contains("clock_mapping")&&!raw.value("gap",false)&&!raw.contains("archive_recovery_gap")){
   mapped_fps=true;const auto lower=std::stoll(raw["clock_mapping"]["offset_lower_ns"].get<std::string>()),upper=std::stoll(raw["clock_mapping"]["offset_upper_ns"].get<std::string>());clock_error=std::max<uint64_t>(clock_error,upper-lower);
   const auto begin=integer(raw["window"]["start_ns"]),end=integer(raw["window"]["end_ns"]);const auto offset=raw.contains("report_presentations")?raw["report_presentations"]["offset"].get<uint32_t>():0,count=raw.contains("report_presentations")?raw["report_presentations"]["count"].get<uint32_t>():0;
   const auto p=frame_events.size();frame_events.resize(p+40);auto*bytes=frame_events.data()+p;std::memcpy(bytes,&begin,8);std::memcpy(bytes+8,&end,8);std::memcpy(bytes+16,&lower,8);std::memcpy(bytes+24,&upper,8);std::memcpy(bytes+32,&offset,4);std::memcpy(bytes+36,&count,4);
  }
 }}
 auto base=samples.finish(record),q=quality.finish(record);std::vector<std::string>ids;for(const auto&[id,m]:base.at("metrics").items())ids.push_back(id);std::map<std::string,uint32_t>identity;for(size_t i=0;i<ids.size();i++)identity[ids[i]]=static_cast<uint32_t>(i);
 auto all=json{{"selection_version",1},{"record_ref",data.metadata.at("record_ref")},{"mode","all"}};
 std::vector<char>points;std::vector<std::string>reasons;std::map<std::string,uint32_t>reason_ids;std::vector<std::string>resource_ids;for(const auto&id:ids)if(!frame_metric(id))resource_ids.push_back(id);
 for(size_t start=0;start<resource_ids.size();start+=64){const auto end=std::min(resource_ids.size(),start+64);std::vector<std::string>batch(resource_ids.begin()+start,resource_ids.begin()+end);ProjectionTask projection(data,all,{{"metric_ids",batch}});
  projection.observe_points([&](const std::string&id,uint64_t at,std::optional<double>value,const std::string&reason){uint32_t reason_id=0;if(!value){if(!reason_ids.contains(reason)){reason_ids[reason]=static_cast<uint32_t>(reasons.size()+1);reasons.push_back(reason);}reason_id=reason_ids.at(reason);}const double number=value.value_or(0);const auto metric=identity.at(id);const auto offset=points.size();points.resize(offset+24);std::memcpy(points.data()+offset,&at,8);std::memcpy(points.data()+offset+8,&number,8);std::memcpy(points.data()+offset+16,&metric,4);std::memcpy(points.data()+offset+20,&reason_id,4);});
  while(!projection.step())if(checkpoint)checkpoint();projection.finish();
 }
 auto ranges=json::array();for(const auto&a:builder.atoms)ranges.push_back(json::array({std::to_string(a.range.begin),std::to_string(a.range.end)}));
 const auto exclusion_packets=(builder.exclusions.size()+127)/128,point_packets=(points.size()+786431)/786432;
 const size_t frame_first=1+builder.atoms.size(),frame_packets=(frame_events.size()+655359)/655360,exclusion_first=frame_first+frame_packets,point_first=exclusion_first+exclusion_packets;
 json header={{"version",1},{"sample_template",base},{"quality_template",q},{"metric_ids",ids},{"atoms",ranges},{"frame_first",frame_first},{"frame_count",frame_packets},{"mapped_fps",mapped_fps},{"clock_error",std::to_string(clock_error)},{"exclusion_first",exclusion_first},{"exclusion_packets",exclusion_packets},{"point_first",point_first},{"point_packets",point_packets},{"point_reasons",reasons}};
 std::vector<char>bytes;std::vector<uint32_t>offsets{0};add_packet(bytes,offsets,header);
 for(const auto&a:builder.atoms){if(checkpoint)checkpoint();auto metrics=json::array();for(const auto&[id,m]:a.metrics)if(identity.contains(id))metrics.push_back(encode_total(identity.at(id),m));add_packet(bytes,offsets,json::array({a.rows,metrics}));}
 for(size_t i=0;i<frame_events.size();i+=655360)add_packet(bytes,offsets,frame_events.data()+i,std::min<size_t>(655360,frame_events.size()-i));
 for(size_t i=0;i<builder.exclusions.size();i+=128){auto values=json::array();for(size_t j=i;j<std::min(i+128,builder.exclusions.size());j++)values.push_back(builder.exclusions[j]);add_packet(bytes,offsets,values);}
 for(size_t i=0;i<points.size();i+=786432)add_packet(bytes,offsets,points.data()+i,std::min<size_t>(786432,points.size()-i));
 data.event_utf8=std::move(bytes);data.event_offsets=std::move(offsets);data.metadata["resource_index_version"]=1;data.validate();
}
void cache_label_results(Dataset&data,const std::vector<json>&results,std::function<void()>checkpoint){
 if(!data.metadata.contains("resource_index_version"))return; // Battery intervals retain raw endpoints and use the shared accumulator.
 auto header=index_header(data);if(header.contains("cached_results"))throw Failure("index_cache_sealed","结果缓存已经封存");auto directory=json::object();std::vector<json>cache;
 for(const auto&result:results){const auto hash=result.at("selection_hash").get<std::string>();if(result.at("record_ref")!=data.metadata.at("record_ref"))throw Failure("cache_identity","缓存来源不匹配");if(directory.contains(hash))continue;directory[hash]=data.event_offsets.size()-1+cache.size();cache.push_back({{"summary",result.at("summary")},{"metric_status",result.at("metric_status")},{"condition_distribution",result.at("condition_distribution")}});}
 header["cached_results"]=directory;std::vector<char>bytes;std::vector<uint32_t>offsets{0};add_packet(bytes,offsets,header);for(size_t i=1;i+1<data.event_offsets.size();i++){if(checkpoint)checkpoint();add_packet(bytes,offsets,data.event_utf8.data()+data.event_offsets[i],data.event_offsets[i+1]-data.event_offsets[i]);}for(const auto&value:cache){if(checkpoint)checkpoint();add_packet(bytes,offsets,value);}
 data.event_utf8=std::move(bytes);data.event_offsets=std::move(offsets);data.resource_header=nullptr;data.validate();
}
std::optional<json> cached_label_result(const Dataset&data,const Selection&selection){const auto&header=index_header(data);if(!header.contains("cached_results")||!header["cached_results"].contains(selection.identity))return {};return packet(data,header["cached_results"][selection.identity].get<size_t>());}
ResourceIndexQuery::ResourceIndexQuery(const Dataset&data,const Selection&selection):data_(data),selection_(selection),header_(index_header(data)),summary_(header_.at("sample_template")),qualities_(header_.at("quality_template")){
 for(auto range:selection.ranges){auto it=std::lower_bound(data.resource_atoms.begin(),data.resource_atoms.end(),range.begin,[](auto r,auto t){return r.end<=t;});for(;it!=data.resource_atoms.end()&&it->begin<range.end;++it)selected_atoms_.push_back(it-data.resource_atoms.begin());}
 summary_["sample_count"]=0;summary_["duration_ms"]=duration(selection.ranges)/1000000;
 for(const auto&id:header_.at("metric_ids"))totals_.push_back(encode_total(totals_.size(),Totals{}));
 for(auto&[id,q]:qualities_.items()){for(auto key:{"effective_time_ns","applicable_time_ns","missing_time_ns","unknown_time_ns","not_applicable_time_ns"})q[key]="0";q["exclusions_count"]=0;q["exclusions"]=json::array();q["exclusions_truncated"]=false;q["unknown_loss"]=false;q["clock_mapping_valid"]=true;q["valid_sample_count"]=0;if(q.contains("value_mean")){q["value_mean"]=nullptr;q["value_weight"]=0.0;}}
}
bool ResourceIndexQuery::step(size_t budget){
 size_t processed=0;
 while(atom_<selected_atoms_.size()&&processed++<std::min<size_t>(budget,32)){
  const auto index=selected_atoms_[atom_++];const auto bounds=data_.resource_atoms[index];const auto lo=bounds.begin,hi=bounds.end;const auto covered=overlap(selection_.ranges,lo,hi);if(!covered)continue;if(covered!=hi-lo)throw Failure("index_selection_boundary","选择没有对齐原子索引，不能近似统计");
  const auto p=packet(data_,1+index);summary_["sample_count"]=summary_["sample_count"].get<uint64_t>()+p.at(0).get<uint64_t>();
  for(const auto&m:p.at(1)){if(!m.is_array()||m.size()!=22)throw Failure("index_metric_row","索引统计列不完整");const auto id=m.at(0).get<size_t>();if(id>=totals_.size())throw Failure("index_metric_id","索引统计指标越界");auto&t=totals_[id];
   t[1]=t[1].get<uint64_t>()+m[1].get<uint64_t>();for(auto k:{2,3})if(!m[k].is_null()){if(t[k].is_null())t[k]=m[k];else t[k]=k==2?std::min(t[k].get<double>(),m[k].get<double>()):std::max(t[k].get<double>(),m[k].get<double>());}
   for(auto k:{4,5})if(!m[k].is_null()&&(t[k].is_null()||m[k].get<uint64_t>()<t[k].get<uint64_t>()))t[k]=m[k];
   for(auto k:{6,7,20,21})t[k]=t[k].get<double>()+m[k].get<double>();for(auto k:{14,15,16,17,18})t[k]=t[k].get<uint64_t>()+m[k].get<uint64_t>();t[19]=t[19].get<uint64_t>()|m[19].get<uint64_t>();
   if(m[8].get<uint64_t>()>=t[8].get<uint64_t>()&&m[8]!=0)for(auto k:{8,9,10})t[k]=m[k];
   if(m[11].get<uint64_t>()>=t[11].get<uint64_t>()&&m[11]!=0)for(auto k:{11,12,13})t[k]=m[k];
  }
 }
 if(atom_<selected_atoms_.size())return false;
 processed=0;while(frame_<header_.at("frame_count").get<size_t>()&&processed++<1){
  const auto packet=header_.at("frame_first").get<size_t>()+frame_++;const auto begin=data_.event_offsets[packet],end=data_.event_offsets[packet+1];if((end-begin)%40)throw Failure("index_frame_window","帧窗口长度无效");
  auto source_bound=[](uint64_t host,int64_t offset)->uint64_t{if(offset>=0)return host>=static_cast<uint64_t>(offset)?host-static_cast<uint64_t>(offset):0;auto add=static_cast<uint64_t>(-(offset+1))+1;return host>UINT64_MAX-add?UINT64_MAX:host+add;};
  for(size_t p=begin;p<end;p+=40){uint64_t lo,hi;int64_t lower,upper;uint32_t offset,count;const auto*bytes=data_.event_utf8.data()+p;std::memcpy(&lo,bytes,8);std::memcpy(&hi,bytes+8,8);std::memcpy(&lower,bytes+16,8);std::memcpy(&upper,bytes+24,8);std::memcpy(&offset,bytes+32,4);std::memcpy(&count,bytes+36,4);if(offset>data_.presentations.size()||count>data_.presentations.size()-offset)throw Failure("index_frame_window","帧呈现索引越界");
   for(auto r:selection_.ranges){const auto a=std::max(lo,source_bound(r.begin,lower)),z=std::min(hi,source_bound(r.end,upper));if(z>a){fps_effective_+=z-a;if(lo>=a&&lo<z)++fps_frames_;for(size_t j=offset;j<size_t(offset)+count;j++)if(data_.presentations[j]>=a&&data_.presentations[j]<z)++fps_frames_;}}
  }
 }
 if(frame_<header_.at("frame_count").get<size_t>())return false;
 processed=0;while(exclusion_<header_.at("exclusion_packets").get<size_t>()&&processed++<std::min<size_t>(budget,32))for(const auto&row:packet(data_,header_.at("exclusion_first").get<size_t>()+exclusion_++)){
  const auto id=row.at(0).get<std::string>();auto&quality=qualities_.at(id);const auto&entry=row.at(1);for(auto r:intersection(selection_.ranges,Ranges{{integer(entry.at("start_ns")),integer(entry.at("end_ns"))}})){quality["exclusions_count"]=quality.at("exclusions_count").get<uint64_t>()+1;if(quality["exclusions"].size()<32){auto item=entry;item["start_ns"]=std::to_string(r.begin);item["end_ns"]=std::to_string(r.end);quality["exclusions"].push_back(std::move(item));}}
 }
 return exclusion_==header_.at("exclusion_packets").get<size_t>();
}
std::pair<json,json>ResourceIndexQuery::finish(){
 const auto&record=data_.metadata.at("record");
 for(size_t i=0;i<totals_.size();i++){
  const auto id=header_.at("metric_ids").at(i).get<std::string>();const auto&t=totals_[i];auto&m=summary_["metrics"][id];const auto count=t[1].get<uint64_t>();m["count"]=count;m["aggregation_weight"]=t[7];m["mean"]=t[7].get<double>()>0?json(t[6].get<double>()/t[7].get<double>()):json(nullptr);
  bool numeric=m.contains("numeric")?m.at("numeric").get<bool>():!header_["sample_template"]["metrics"][id]["min"].is_null();
  if(count&&numeric){double lo=t[2].is_null()?0:t[2].get<double>(),hi=t[3].is_null()?0:t[3].get<double>();if(t[4]!=t[5]){lo=std::min(0.0,lo);hi=std::max(0.0,hi);}m["min"]=lo;m["max"]=hi;}else m["min"]=m["max"]=nullptr;
  if(m.contains("parent_metric_id")){m["last"]=t[9];m["health"]=t[10];}
  if(m.contains("details")){m["mean"]=m["min"]=m["max"]=nullptr;m["details"]=t[12];m["details_host_time_ns"]=count?t[13]:json(nullptr);}
  if(qualities_.contains(id)){auto&q=qualities_[id];const auto flags=t[19].get<uint64_t>();q["effective_time_ns"]=std::to_string(t[14].get<uint64_t>());q["applicable_time_ns"]=std::to_string(t[15].get<uint64_t>());q["missing_time_ns"]=std::to_string(t[16].get<uint64_t>());q["unknown_time_ns"]=std::to_string(t[17].get<uint64_t>());q["not_applicable_time_ns"]=std::to_string(t[18].get<uint64_t>());q["coverage"]=t[15].get<uint64_t>()?json(100.0*t[14].get<uint64_t>()/t[15].get<uint64_t>()):json(nullptr);q["unknown_loss"]=bool(flags&1)||t[17].get<uint64_t>()>0;q["clock_mapping_valid"]=(flags&2)?json(false):(flags&4)?json(nullptr):json(true);q["valid_sample_count"]=count;q["exclusions_truncated"]=q["exclusions_count"].get<uint64_t>()>q["exclusions"].size();if(q.contains("value_mean")){q["value_weight"]=t[21];q["value_mean"]=t[21].get<double>()>0?json(t[20].get<double>()/t[21].get<double>()):json(nullptr);}if(id=="slow_frames")q["budget_eligible_time_ns"]=q.value("budget_applicability","")=="applicable"?q["effective_time_ns"]:json("0");}
 }
 if(summary_["metrics"].contains("fps")){
  auto&m=summary_["metrics"]["fps"];if(header_.value("mapped_fps",false)){m["mean"]=fps_effective_?json(fps_frames_*1e9/fps_effective_):json(nullptr);m["presented_frame_count"]=fps_frames_;m["clock_error_interval_ns"]=header_["clock_error"];m["range_precision"]="bounded_device_clock_mapping";m["effective_time_ns"]=std::to_string(fps_effective_);}
  else m["effective_time_ns"]=std::to_string(static_cast<uint64_t>(m.at("aggregation_weight").get<double>()));
  m["applicable_time_ns"]=std::to_string(duration(selection_.ranges));m["coverage"]=duration(selection_.ranges)?json(100.0*integer(m["effective_time_ns"])/duration(selection_.ranges)):json(nullptr);
 }
 return {summary_,qualities_};
}
}
