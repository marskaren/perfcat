#include "perfcat/report_projection.hpp"
#include "perfcat/report_index.hpp"
#include "perfcat/components.hpp"
#include "perfcat/frame_time.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace perfcat::report {
ProjectionTask::ProjectionTask(const Dataset&data,const json&selection,const json&options)
    :data_(data),selection_(resolve(data.metadata,selection)),viewing_(selection_.ranges),
     origin_(integer(data.metadata.at("record_range")[0])),total_(duration(selection_.ranges)),device_time_(device_frame_time(data.metadata.at("record"))){
    const auto ids=options.value("metric_ids",data.metadata.at("record").at("selected_metrics"));
    if(!ids.is_array()||ids.size()>64)throw Failure("projection_metrics","最多64条投影序列");
    for(const auto&id:ids)ids_.insert(id.get<std::string>());
    pixels_=std::clamp<size_t>(options.value("pixels",1000U),64,2000);
    if(options.contains("view_ranges"))viewing_=intersection(viewing_,decode_ranges(options["view_ranges"]));
    viewing_duration_=duration(viewing_);
    for(auto r:viewing_){cuts_.push_back(r.begin);cuts_.push_back(r.end);}
    uint64_t offset=0;for(auto r:selection_.ranges){offsets_.push_back(offset);offset+=r.end-r.begin;}
    for(const auto&label:selection_.labels)for(auto r:decode_ranges(label.at("available_ranges"))){cuts_.push_back(r.begin);cuts_.push_back(r.end);}
    std::sort(cuts_.begin(),cuts_.end());cuts_.erase(std::unique(cuts_.begin(),cuts_.end()),cuts_.end());
    const auto caps=data.metadata.value("frame_capabilities",json::object());
    frame_source_=data.metadata.value("has_frames",false)&&caps.value("mapped",false)&&caps.value("validity",false)&&data.frames.size()>0;
    if(data.metadata.contains("resource_index_version"))index_header_=index_header(data);
}
void ProjectionTask::point(const std::string&id,uint64_t at,std::optional<double>value,const std::string&reason){
    if(!ids_.contains(id))return;auto&state=states_[id];if(!value)++state.run;
    auto selected=std::lower_bound(viewing_.begin(),viewing_.end(),at,[](auto r,auto t){return r.end<t;});
    if(selected==viewing_.end()||at<selected->begin)return;size_t segment=selected-viewing_.begin();
    if(point_observer_){point_observer_(id,at,value,reason);return;}
    const auto r=viewing_[segment];
    const auto segment_pixels=std::max<uint64_t>(1,uint64_t(double(pixels_)*(r.end-r.begin)/std::max<uint64_t>(1,viewing_duration_)));
    const auto bin=std::min<uint64_t>(segment_pixels-1,static_cast<uint64_t>(double(at-r.begin)*segment_pixels/std::max<uint64_t>(1,r.end-r.begin)));
    const auto cut=static_cast<uint64_t>(std::upper_bound(cuts_.begin(),cuts_.end(),at)-cuts_.begin());
    // Partition by Label boundaries before reducing: a short scene and a peak
    // on either side of its edge cannot disappear into a long-record bucket.
    auto&points=cells_[id][{segment,(cut<<32)|bin}].points;
    points.push_back({at,(uint64_t(segment)<<32)|state.run,value,reason});
    if(points.size()>8){
        const auto first=points.front(),last=points.back();auto minimum=points.end(),maximum=points.end(),gap=points.end();
        for(auto it=points.begin();it!=points.end();++it){if(!it->value){gap=it;continue;}if(minimum==points.end()||*it->value<*minimum->value)minimum=it;if(maximum==points.end()||*it->value>*maximum->value)maximum=it;}
        std::vector<Point>keep{first,last};if(minimum!=points.end())keep.push_back(*minimum);if(maximum!=points.end())keep.push_back(*maximum);if(gap!=points.end())keep.push_back(*gap);points=std::move(keep);
    }
}
void ProjectionTask::sample(const json&event){
    const auto at=number(event,"host_timestamp_ns");const auto&raw=event.value("raw",json::object());
    for(const auto&health:raw.value("health_events",json::array())){
        const auto parent=health.value("metric_id","");
        for(const auto&id:ids_)if(id==parent||component_parent(id)==parent){if(frame_source_&&frame_metric(id))continue;point(id,number(health,"host_time_ns",at),{},"health_invalidated");states_[id].held=false;}
    }
    auto expanded=expanded_metrics(event.at("metrics"));
    for(const auto&id:ids_){const auto parent=component_parent(id);if(!parent.empty()&&expanded.contains(parent)&&!expanded.contains(id))expanded[id]={{"value",nullptr},{"health","unknown"}};}
    for(auto it=expanded.begin();it!=expanded.end();++it){
        const auto&id=it.key();if(!ids_.contains(id)||(frame_source_&&(id=="fps"||id=="frame_interval"||id=="tool_jank"||id=="tool_big_jank")))continue;
        const auto&m=it.value();const auto value=m.value("value",json(nullptr));if(!value.is_number()&&!value.is_null())continue;
        if(!m.value("fresh_observation",true)&&m.value("health","")=="valid")continue;
        auto&state=states_[id];const auto observed=number(m,"observation_host_lower_ns",at);
        if(state.held&&observed>state.until){point(id,state.until,{},"hold_expired");state.held=false;}
        const bool valid=m.value("health","")=="valid"&&value.is_number()&&std::isfinite(value.get<double>());
        point(id,observed,valid?std::optional<double>(value.get<double>()):std::nullopt,valid?"":m.value("health","unknown"));
        state.last_at=observed;const auto period=number(m,"sampling_period_ns",1000000000ULL);
        const auto ttl=2*std::min<uint64_t>(period,14400000000000ULL)+1000000000ULL;
        state.until=observed>UINT64_MAX-ttl?UINT64_MAX:observed+ttl;state.held=valid;
    }
}
void ProjectionTask::frame(const FrameFact&f){
    if(!frame_source_)return;
    constexpr uint64_t second=1000000000ULL;
    const auto context=(uint64_t(f.segment)<<32)|(device_time_?0:f.condition);
    const bool valid=(f.flags&IntervalValid)&&f.interval&&f.interval<=f.host;
    const auto begin=valid?f.host-f.interval:f.host;
    if(valid){
        if(previous_frame_&&(begin!=previous_frame_||context!=previous_context_))point("frame_interval",begin,{},"frame_discontinuity");
        point("frame_interval",f.host,f.interval/1e6);
    }else point("frame_interval",f.host,{},"unclosed_interval");
    previous_frame_=f.host;previous_context_=context;
    if(contains(selection_.ranges,f.host)&&f.host>=origin_){
        auto&b=buckets_[(f.host-origin_)/second];++b.count;
        if(valid&&(f.flags&ToolClassified)){b.janks+=bool(f.flags&Jank);b.bigs+=bool(f.flags&BigJank);}
    }
    if(!valid)return;
    for(auto r:intersection(selection_.ranges,Ranges{{begin,f.host}})){
        r.begin=std::max(r.begin,origin_);if(r.end<=r.begin)continue;
        for(auto k=(r.begin-origin_)/second;k<=(r.end-1-origin_)/second&&k<28800;++k){
            auto&b=buckets_[k];const auto lo=std::max(r.begin,origin_+k*second),hi=std::min(r.end,origin_+(k+1)*second);
            const auto ns=hi>std::max(lo,b.last)?hi-std::max(lo,b.last):0;b.covered+=ns;b.last=std::max(b.last,hi);
            if(f.flags&ToolClassified){if(f.flags&JankKnown)b.jank_covered+=ns;if(f.flags&BigJankKnown)b.big_covered+=ns;}
            if(!b.seen){b.context=context;b.seen=true;}else if(b.context!=context)b.mixed=true;
        }
    }
}
bool ProjectionTask::step(size_t budget){
    if(index_header_.is_object()){
        const auto packets=index_header_.at("point_packets").get<size_t>();size_t processed=0;
        while(index_packet_<packets&&processed<std::min<size_t>(budget,4096)){
            const auto packet=index_header_.at("point_first").get<size_t>()+index_packet_;const auto begin=data_.event_offsets.at(packet),end=data_.event_offsets.at(packet+1);
            const auto count=(end-begin)/24;
            while(index_point_<count&&processed++<std::min<size_t>(budget,4096)){
                const auto*p=data_.event_utf8.data()+begin+24*index_point_++;uint64_t at;double value;uint32_t metric,reason;std::memcpy(&at,p,8);std::memcpy(&value,p+8,8);std::memcpy(&metric,p+16,4);std::memcpy(&reason,p+20,4);
                point(index_header_.at("metric_ids").at(metric),at,reason?std::nullopt:std::optional<double>(value),reason?index_header_.at("point_reasons").at(reason-1).get<std::string>():"");
            }
            if(index_point_==count){++index_packet_;index_point_=0;}
        }
        if(index_packet_<packets)return false;cursor_events_=data_.event_offsets.size()-1;
    }else{size_t events=0;while(cursor_events_+1<data_.event_offsets.size()&&events++<std::min<size_t>(budget,32))sample(data_.event(cursor_events_++,false));if(cursor_events_+1<data_.event_offsets.size())return false;}
    const auto through=std::min(data_.frames.size(),cursor_frames_+std::min<size_t>(budget,4096));for(;cursor_frames_<through;++cursor_frames_)frame(data_.frames.at(cursor_frames_));
    return cursor_frames_==data_.frames.size();
}
json ProjectionTask::finish(){
    if(cursor_events_+1<data_.event_offsets.size()||cursor_frames_!=data_.frames.size())throw Failure("projection_pending","曲线投影尚未完成");
    constexpr uint64_t second=1000000000ULL;
    if(frame_source_)for(auto r:selection_.ranges){
        for(auto k=(r.begin-origin_+second-1)/second;k<(r.end-origin_)/second&&k<28800;++k){
            const auto&b=buckets_[k];const auto at=origin_+(k+1)*second;const bool complete=b.covered==second&&!b.mixed;
            point("fps",at,complete?std::optional<double>(double(b.count)):std::nullopt,"incomplete_bucket");
            point("tool_jank",at,complete&&b.jank_covered==second?std::optional<double>(double(b.janks)):std::nullopt,"unclassified_bucket");
            point("tool_big_jank",at,complete&&b.big_covered==second?std::optional<double>(double(b.bigs)):std::nullopt,"unclassified_bucket");
        }
    }
    for(auto&[id,state]:states_)if(state.held)point(id,state.until,{},"hold_expired");
    json series=json::object();
    for(const auto&id:ids_){
        std::vector<Point>all;for(auto&[key,cell]:cells_[id])all.insert(all.end(),cell.points.begin(),cell.points.end());
        std::stable_sort(all.begin(),all.end(),[](const auto&a,const auto&b){return a.at<b.at;});
        auto points=json::array();std::optional<Point>previous;
        for(const auto&p:all){
            if(previous&&p.at==previous->at&&p.value==previous->value)continue;
            const auto selected=std::lower_bound(selection_.ranges.begin(),selection_.ranges.end(),p.at,[](auto r,auto t){return r.end<t;});
            const size_t segment=selected-selection_.ranges.begin();const uint64_t elapsed=offsets_[segment]+p.at-selected->begin;
            points.push_back({{"t",double(p.at-origin_)/1e9},{"x",double(elapsed)/1e9},{"ns",std::to_string(p.at)},
                {"value",p.value?json(*p.value):json(nullptr)},{"run",std::to_string(p.run)},{"segment",segment},{"reason",p.value?"":p.reason}});previous=p;
        }
        series[id]=std::move(points);
    }
    auto segments=json::array();for(size_t i=0;i<selection_.ranges.size();i++){auto r=selection_.ranges[i];segments.push_back({{"range",encode(Ranges{r})[0]},{"t",double(r.begin-origin_)/1e9},{"x",double(offsets_[i])/1e9},{"duration",double(r.end-r.begin)/1e9}});}
    return {{"selection_hash",selection_.identity},{"series",series},{"segments",segments},{"view_ranges",encode(viewing_)},{"statistics_source",false},{"projection_version","report-minmax-label-boundaries-v1"},{"pixels",pixels_}};
}
}
