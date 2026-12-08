#include "perfcat/report_dataset.hpp"
#include "perfcat/report_index.hpp"
#include "perfcat/report_conditions.hpp"
#include "perfcat/analysis_thresholds.hpp"
#include "perfcat/frame_metrics.hpp"
#include <cstring>
#include <set>

namespace perfcat::report {
void FrameColumns::resize(size_t count){
    if(count>3500000)throw Failure("frame_budget","每记录最多350万帧");
    for(auto& column:times)column.resize(count);for(auto& column:categories)column.resize(count);
}
void* FrameColumns::column(unsigned index){if(index<7)return times[index].data();if(index<10)return categories[index-7].data();throw Failure("column_id","未知帧数据列");}
FrameFact FrameColumns::at(size_t i)const{return {times[0][i],times[1][i],times[2][i],times[3][i],times[4][i],times[5][i],times[6][i],categories[0][i],categories[1][i],categories[2][i]};}
void FrameColumns::append(const FrameFact& f){
    if(size()>=3500000)throw Failure("frame_budget","每记录最多350万帧");
    const std::array<uint64_t,7> values={f.host,f.device,f.interval,f.lower,f.upper,f.device_delta,f.prev3};
    for(size_t i=0;i<7;++i)times[i].push_back(values[i]);categories[0].push_back(f.segment);categories[1].push_back(f.condition);categories[2].push_back(f.flags);
}
void Dataset::allocate(const json& counts){
    const auto f=counts.at("frames").get<uint64_t>(),e=counts.at("events").get<uint64_t>(),b=counts.at("event_bytes").get<uint64_t>(),p=counts.at("presentations").get<uint64_t>();
    if(f>3500000||e>1000000||b>512ULL*1024*1024||p>7000000||f*68+(e+1)*4+b+p*8>512ULL*1024*1024)throw Failure("expanded_budget","展开事实超过每记录512MiB预算");
    frames.resize(static_cast<size_t>(f));event_offsets.resize(static_cast<size_t>(e+1));event_utf8.resize(static_cast<size_t>(b));presentations.resize(static_cast<size_t>(p));
}
void* Dataset::column(unsigned index){
    if(index<10)return frames.column(index);
    if(index==10)return event_offsets.data();if(index==11)return event_utf8.data();if(index==12)return presentations.data();
    throw Failure("column_id","未知分析数据列");
}
void Dataset::validate(bool cached_results)const{
    if(metadata.at("format")!=analysis_version||metadata.value("schema","")!="report-columns-v1")throw Failure("format_version","不支持的分析格式");
    const auto& record=metadata.at("record");
    for(const auto*key:{"id","sealed_data_revision","analysis_revision","metadata_revision"})if(record.contains(key)&&record.at(key)!=metadata.at("record_ref").at(key))throw Failure("record_identity","数据包身份与内部记录不一致");
    const auto algorithm=record.value("frame_time_contract","");
    if(!algorithm.empty()&&algorithm!="device_monotonic_fixed_epoch_v1")throw Failure("frame_contract","不支持的帧时间契约");
    if(metadata.at("labels").size()>1000)throw Failure("label_budget","每记录最多1000个Label");
    if(frames.size()*68ULL+event_offsets.size()*4ULL+event_utf8.size()+presentations.size()*8ULL>512ULL*1024*1024)throw Failure("expanded_budget","展开事实超过每记录512MiB预算");
    if(event_offsets.empty()||event_offsets.front()!=0||event_offsets.back()!=event_utf8.size())throw Failure("event_directory","事件数据目录无效");
    for(size_t i=1;i<event_offsets.size();++i)if(event_offsets[i]<=event_offsets[i-1]||event_offsets[i]-event_offsets[i-1]>1024*1024)throw Failure("event_budget","事件乱序、为空或单条超过1MiB");
    frame_blocks.clear();
    for(size_t i=0;i<frames.size();++i){const auto frame=frames.at(i);
        if(frame.upper<frame.lower||frame.flags>=32768||(i&&frame.host<frames.times[0][i-1]))throw Failure("frame_fact","帧时间、顺序或标志非法");
        const auto lo=std::min(frame.lower,frame.interval<=frame.host?frame.host-frame.interval:frame.host),hi=std::max(frame.upper,frame.host);
        if(i%4096==0)frame_blocks.push_back({lo,hi});else{auto&block=frame_blocks.back();block.begin=std::min(block.begin,lo);block.end=std::max(block.end,hi);}
    }
    resolve(metadata,{{"selection_version",1},{"record_ref",metadata.at("record_ref")},{"mode","all"}});
    if(metadata.contains("resource_index_version"))validate_resource_index(*this,cached_results);
}
void Dataset::append_event(json value){
    append_conditions(metadata,value);
    if(event_offsets.size()>1000000)throw Failure("event_budget","每记录最多100万条事件");
    if(event_offsets.empty())event_offsets.push_back(0);
    if(value.contains("raw")){
        auto&raw=value["raw"];raw.erase("frames");
        if(raw.contains("new_presented_ns")){
            const auto& times=raw["new_presented_ns"];raw["report_presentations"]={{"offset",presentations.size()},{"count",times.size()}};
            if(times.size()>65536||presentations.size()+times.size()>7000000)throw Failure("presentation_budget","呈现时间数量超过预算");
            for(const auto& time:times)presentations.push_back(integer(time));raw.erase("new_presented_ns");
        }
    }
    const auto text=value.dump();if(text.size()>1024*1024||event_utf8.size()+text.size()+presentations.size()*8ULL+event_offsets.size()*4ULL+frames.size()*68ULL>512ULL*1024*1024)throw Failure("event_budget","事件数据超过预算");
    event_utf8.insert(event_utf8.end(),text.begin(),text.end());event_offsets.push_back(static_cast<uint32_t>(event_utf8.size()));
}
json Dataset::event(size_t i,bool reconstruct_presentations)const{
    auto value=json::parse(event_utf8.begin()+event_offsets[i],event_utf8.begin()+event_offsets[i+1]);
    if(value.contains("raw")&&value["raw"].contains("report_presentations")){
        auto&raw=value["raw"];const auto start=raw["report_presentations"].at("offset").get<uint64_t>(),count=raw["report_presentations"].at("count").get<uint64_t>();
        if(start>presentations.size()||count>presentations.size()-start||count>65536)throw Failure("presentation_budget","呈现时间索引非法或单事件超限");
        if(!reconstruct_presentations)return value;
        auto times=json::array();for(uint64_t j=start;j<start+count;++j)times.push_back(std::to_string(presentations[static_cast<size_t>(j)]));raw["new_presented_ns"]=std::move(times);
        raw.erase("report_presentations");
    }
    return value;
}
AnalysisTask::AnalysisTask(const Dataset&data,const json&spec)
    :data_(data),selection_(resolve(data.metadata,spec)),samples_(selection_.ranges),quality_(selection_.ranges){
    if(data.metadata.contains("resource_index_version"))if(auto cached=cached_label_result(data,selection_)){auto result=selection_.result(data.metadata);result.update(*cached);result["record"]=data.metadata.at("record");completed_=std::move(result);return;}
    condition_metadata_={{"record",data.metadata.at("record")},{"condition_timeline",data.metadata.value("condition_timeline",json::array())}};collect_conditions_=!data.metadata.contains("condition_timeline");
    if(data.metadata.contains("resource_index_version"))index_=std::make_shared<ResourceIndexQuery>(data,selection_);
    const auto&selected=data.metadata.at("record").at("selected_metrics");
    const bool selected_frame=std::any_of(selected.begin(),selected.end(),[](const json&id){return frame_metric(id.get<std::string>());});
    if(data.metadata.value("has_frames",false)&&selected_frame){
        const auto cap=data.metadata.value("frame_capabilities",json::object());
        frames_=std::make_unique<FrameSummary>(data.metadata.at("record"),selection_.ranges,
            FrameCapabilities{cap.value("mapped",false),cap.value("validity",false),cap.value("budget",false),cap.value("system",false),cap.value("tool",false)});
    }
}
bool AnalysisTask::step(size_t budget){
    if(completed_)return true;
    if(index_){if(!index_->step(budget))return false;event_cursor_=data_.event_offsets.size()-1;}
    size_t events=0;
    while(event_cursor_+1<data_.event_offsets.size()&&events++<std::min<size_t>(budget,32)){
        auto event=data_.event(event_cursor_++,false);std::span<const uint64_t> times;
        if(event.contains("raw")&&event["raw"].contains("report_presentations")){const auto&index=event["raw"]["report_presentations"];times=std::span(data_.presentations).subspan(index.at("offset").get<size_t>(),index.at("count").get<size_t>());}
        samples_.add(event,times);quality_.add(event);if(collect_conditions_)append_conditions(condition_metadata_,event);
    }
    if(event_cursor_+1<data_.event_offsets.size())return false;
    while(frame_cursor_<data_.frames.size()&&frame_cursor_%4096==0&&!data_.frame_blocks.empty()){
        const auto bounds=data_.frame_blocks[frame_cursor_/4096];auto found=std::lower_bound(selection_.ranges.begin(),selection_.ranges.end(),bounds.begin,[](auto r,auto at){return r.end<=at;});
        if(found!=selection_.ranges.end()&&found->begin<=bounds.end)break;frame_cursor_=std::min(data_.frames.size(),frame_cursor_+4096);
    }
    const auto through=std::min(data_.frames.size(),frame_cursor_+std::min<size_t>(budget,4096));
    for(;frame_cursor_<through;++frame_cursor_)if(frames_)frames_->add(data_.frames.at(frame_cursor_));
    return frame_cursor_==data_.frames.size();
}
json AnalysisTask::finish(){
    if(completed_)return *completed_;
    if(event_cursor_+1<data_.event_offsets.size()||frame_cursor_!=data_.frames.size())throw Failure("analysis_pending","统计尚未完成");
    const auto&record=data_.metadata.at("record");auto indexed=index_?index_->finish():std::pair<json,json>{};
    auto summary=index_?std::move(indexed.first):samples_.finish(record);
    if(frames_)frames_->finish(summary);
    const auto qualities=index_?std::move(indexed.second):quality_.finish(record);
    for(auto it=qualities.begin();it!=qualities.end();++it)if(summary["metrics"].contains(it.key())){
        auto&m=summary["metrics"][it.key()];if(power_metric(it.key())){m["quality"]=json::object();for(auto key:{"coverage","effective_time_ns","applicable_time_ns","unknown_time_ns","supply_excluded_time_ns","selected_time_ns","coverage_policy"})m["quality"][key]=m[key];m["quality"]["valid_sample_count"]=m["count"];m["quality"]["unknown_loss"]=m["unknown_time_ns"]!="0";m["quality"]["clock_mapping_valid"]=m["count"].get<uint64_t>()>0;continue;}m["quality"]=it.value();m["quality"]["valid_sample_count"]=m.value("count",0);
        for(auto key:{"coverage","effective_time_ns","applicable_time_ns","unknown_time_ns","not_applicable_time_ns","missing_time_ns","unknown_loss","clock_mapping_valid"})if(it.value().contains(key))m[key]=it.value().at(key);
        if(it.value().contains("value_mean")){m["mean"]=it.value()["value_mean"];m["aggregation_weight"]=it.value()["value_weight"];}m["coverage_policy"]="applicability-v1.3";
    }
    apply_unavailable_metrics(summary,record);
    summary["threshold_results"]=evaluate_statistics_thresholds(summary,record.value("statistics_thresholds",json::object()));
    auto statuses=json::object();
    for(auto it=summary["metrics"].begin();it!=summary["metrics"].end();++it){
        const auto&m=it.value();bool has_value=false;
        for(const auto*key:{"observed_total","mean","one_percent_low_fps","event_count","slow_count","long_count","jank_count"})if(m.contains(key)&&m[key].is_number())has_value=true;
        auto reasons=json::array();const auto state=selection_.ranges.empty()?"empty_selection":has_value?"available":"unavailable";
        if(selection_.ranges.empty())reasons.push_back("no_selected_intervals");else if(!has_value)reasons.push_back("no_valid_observations");
        if(m.contains("coverage")&&m["coverage"].is_number()&&m["coverage"].get<double>()<99)reasons.push_back("insufficient_coverage");
        if(m.value("small_sample",false)||m.value("one_percent_low_small_sample",false))reasons.push_back("small_sample");
        statuses[it.key()]={{"state",state},{"reasons",reasons}};
    }
    auto result=selection_.result(data_.metadata);result["summary"]=std::move(summary);result["record"]=record;result["metric_status"]=std::move(statuses);result["condition_distribution"]=condition_distribution(condition_metadata_,selection_);
    completed_=result;return result;
}
}
