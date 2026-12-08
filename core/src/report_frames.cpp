#include "perfcat/report_frames.hpp"
#include "perfcat/frame_time.hpp"
#include "perfcat/stability.hpp"
#include <algorithm>
#include <cmath>

namespace perfcat::report {
namespace {
json value_or_null(bool available,double value){return available&&std::isfinite(value)?json(value):json(nullptr);}
}
void FrameIntervals::add(uint64_t ns){
    pending_.push_back(ns);++count_;total_ns_+=static_cast<double>(ns);
    min_=std::min(min_,ns);max_=std::max(max_,ns);
    if(pending_.size()<512)return;
    prepare();
    Run merged;merged.swap(pending_);
    size_t level=0;
    while(level<runs_.size()&&runs_[level]){
        const auto& previous=*runs_[level];Run next;next.reserve(previous.size()+merged.size());
        std::merge(previous.begin(),previous.end(),merged.begin(),merged.end(),std::back_inserter(next));
        merged.swap(next);runs_[level++].reset();
    }
    if(level==runs_.size())runs_.emplace_back();
    runs_[level]=std::make_shared<const Run>(std::move(merged));
}
void FrameIntervals::prepare(){std::sort(pending_.begin(),pending_.end());}
uint64_t FrameIntervals::rank(uint64_t one_based)const{
    if(one_based==1)return min_;
    if(one_based==count_)return max_;
    auto lo=min_,hi=max_;
    while(lo<hi){
        const auto mid=lo+(hi-lo)/2;
        auto below=[&](const Run& run){return std::upper_bound(run.begin(),run.end(),mid)-run.begin();};
        uint64_t n=below(pending_);for(const auto&run:runs_)if(run)n+=below(*run);
        if(n>=one_based)hi=mid;else lo=mid+1;
    }
    return lo;
}
double FrameIntervals::largest_sum_ns(uint64_t count)const{
    const auto threshold=rank(count_-count+1);
    double sum=0;
    auto add_larger=[&](const Run&run){
        const auto first=std::upper_bound(run.begin(),run.end(),threshold);
        for(auto it=first;it!=run.end();++it)sum+=static_cast<double>(*it);
        count-=static_cast<uint64_t>(run.end()-first);
    };
    add_larger(pending_);for(const auto&run:runs_)if(run)add_larger(*run);
    return sum+static_cast<double>(count)*threshold;
}
FrameSummary::FrameSummary(const json& record,Ranges selection,FrameCapabilities capabilities)
    : ranges_(normalize(std::move(selection))),record_(record),caps_(capabilities),
      origin_(integer(record.at("actual_start_host_ns"))),duration_(duration(ranges_)),device_time_(device_frame_time(record)) {}
void FrameSummary::add_tool(Tool& total,const FrameFact& frame,bool known,bool event){
    if(!(frame.flags&ToolApplicable)||!contains(ranges_,frame.host))return;
    ++total.valid;
    if(!(frame.flags&ToolClassified)||!known||!frame.interval||frame.interval>frame.host)return;
    ++total.eligible;total.events+=event;
    const auto lo=std::max(frame.host-frame.interval,total.end);
    if(frame.host>lo)total.time+=overlap(ranges_,lo,frame.host);
    total.end=std::max(total.end,frame.host);
}
void FrameSummary::add(const FrameFact& frame){
    if(frame.upper<frame.lower)throw Failure("frame_mapping","帧映射上下界倒置");
    auto range=std::upper_bound(ranges_.begin(),ranges_.end(),frame.lower,[](auto t,auto r){return t<r.begin;});
    const bool endpoint=range!=ranges_.begin()&&frame.upper<std::prev(range)->end;
    if(!endpoint&&caps_.mapped){
        auto it=std::lower_bound(ranges_.begin(),ranges_.end(),frame.lower,[](auto r,auto t){return r.end<=t;});
        if(it!=ranges_.end()&&frame.upper>=it->begin)++uncertain_;
    }
    if(endpoint){
        if(frame.flags&IntervalPresent)endpoint_intervals_.add(frame.interval);
        if(frame.flags&SlowKnown){++slow_eligible_;slow_count_+=bool(frame.flags&Slow);}
        if(caps_.validity&&(frame.flags&IntervalValid)&&frame.device_delta){++long_eligible_;long_count_+=frame.device_delta>100000000ULL;}
        if(caps_.system&&caps_.validity&&(frame.flags&SystemPopulation)){++population_;if(frame.flags&SystemKnown){++classified_;system_jank_+=bool(frame.flags&SystemJank);}}
        if(caps_.tool){add_tool(jank_,frame,frame.flags&JankKnown,frame.flags&Jank);add_tool(big_,frame,frame.flags&BigJankKnown,frame.flags&BigJank);}
    }
    if(!caps_.mapped||!caps_.validity)return;
    // Preserve the legacy membership distinctions: endpoint distribution,
    // complete intervals, raw-origin buckets, and overlap-based stutter.
    if(contains(ranges_,frame.host)&&frame.host>=origin_)++buckets_[(frame.host-origin_)/1000000000ULL].count;
    const bool valid=(frame.flags&IntervalValid)&&frame.interval&&frame.interval<=frame.host;
    if(!valid){previous_at_=0;return;}
    const auto context=(uint64_t(frame.segment)<<32)|(device_time_?0:frame.condition);
    const auto begin=frame.host-frame.interval;
    const bool complete=endpoint&&frame.lower>=frame.interval&&encloses(ranges_,frame.lower-frame.interval,frame.upper);
    if(complete){
        closed_.add(frame.interval/1e6);
        if(previous_at_==begin&&context==previous_context_&&encloses(ranges_,begin,frame.host)){
            ++pairs_;delta_duration_+=frame.interval;
            if(std::max(frame.interval,previous_delta_)-std::min(frame.interval,previous_delta_)>100000000ULL)++delta_count_;
        }
        previous_at_=frame.host;previous_delta_=frame.interval;previous_context_=context;
        if(device_time_||!caps_.budget||!(frame.flags&BudgetBoundary))low_intervals_.add(frame.interval);
        if(caps_.tool&&(frame.flags&ToolClassified)&&(frame.flags&Prev3Known)){
            ++small_eligible_;
            if(frame.interval<=uint64_t(INT64_MAX)/24&&frame.prev3<=uint64_t(INT64_MAX)/2&&3*frame.interval>2*frame.prev3&&24*frame.interval>1000000000ULL)++small_count_;
        }
    }
    for(auto clipped:intersection(ranges_,Ranges{{begin,frame.host}})){
        auto lo=clipped.begin,hi=clipped.end;
        if(caps_.tool&&(frame.flags&ToolClassified)&&(frame.flags&JankKnown)){
            if(hi>std::max(lo,eligible_end_))eligible_time_+=hi-std::max(lo,eligible_end_);eligible_end_=std::max(eligible_end_,hi);
            if(frame.flags&Jank){if(hi>std::max(lo,stutter_end_))stutter_time_+=hi-std::max(lo,stutter_end_);stutter_end_=std::max(stutter_end_,hi);}
        }
        lo=std::max(lo,origin_);if(hi<=lo)continue;
        const auto first=(lo-origin_)/1000000000ULL,last=(hi-1-origin_)/1000000000ULL;
        for(auto k=first;k<=last&&k<28800;++k){
            auto& bucket=buckets_[k];auto a=std::max(lo,origin_+k*1000000000ULL),z=std::min(hi,origin_+(k+1)*1000000000ULL);
            if(z>std::max(a,bucket.last))bucket.covered+=z-std::max(a,bucket.last);bucket.last=std::max(bucket.last,z);
            if(!bucket.seen){bucket.context=context;bucket.seen=true;}else if(bucket.context!=context)bucket.mixed=true;
        }
    }
}
void FrameSummary::finish(json& summary){
    auto& metrics=summary.at("metrics");
    endpoint_intervals_.prepare();low_intervals_.prepare();
    const auto n=endpoint_intervals_.size();
    if(metrics.contains("frame_interval")){
        auto& m=metrics["frame_interval"];
        m["count"]=n;m["small_sample"]=n<100;m["aggregation"]="closed_interval_nearest_rank_v1";
        m["mean"]=value_or_null(n,endpoint_intervals_.mean_ms());m["min"]=n?json(endpoint_intervals_.rank(1)/1e6):json(nullptr);m["max"]=n?json(endpoint_intervals_.rank(n)/1e6):json(nullptr);
        m["p95_ms"]=n?json(endpoint_intervals_.rank(static_cast<uint64_t>(std::ceil(n*.95)))/1e6):json(nullptr);
        m["p99_ms"]=n?json(endpoint_intervals_.rank(static_cast<uint64_t>(std::ceil(n*.99)))/1e6):json(nullptr);
    }
    if(metrics.contains("slow_frames")){
        auto&m=metrics["slow_frames"];m["mean"]=m["min"]=m["max"]=nullptr;m["count"]=slow_eligible_;
        m["slow_count"]=slow_eligible_?json(slow_count_):json(nullptr);m["slow_ratio"]=value_or_null(slow_eligible_,slow_eligible_?100.0*slow_count_/slow_eligible_:0);m["aggregation"]="eligible_closed_interval_count_v1";
    }
    if(metrics.contains("long_frames")){
        auto&m=metrics["long_frames"];m["mean"]=m["min"]=m["max"]=nullptr;m["unit"]="次";m["count"]=long_eligible_;m["aggregation"]="closed_interval_over_100ms_v1";
        m["long_count"]=long_eligible_?json(long_count_):json(nullptr);m["long_ratio"]=value_or_null(long_eligible_,long_eligible_?100.0*long_count_/long_eligible_:0);
        if(!caps_.validity)m["reason"]="旧记录没有闭合间隔连续性标记，无法可靠重算客观长帧";
    }
    if(metrics.contains("system_jank")){
        auto&m=metrics["system_jank"];m["mean"]=m["min"]=m["max"]=nullptr;m["count"]=classified_;m["unit"]="次";m["aggregation"]="classified_presented_frames_v1";
        m["jank_count"]=classified_?json(system_jank_):json(nullptr);m["jank_ratio"]=value_or_null(classified_,classified_?100.0*system_jank_/classified_:0);
        m["classification_coverage"]=value_or_null(population_,population_?100.0*classified_/population_:0);
        if(caps_.system&&caps_.validity){m["valid_presented_frames"]=population_;m["unclassified_frames"]=population_-classified_;}
        else m["reason"]="记录缺少逐帧系统分类，无法重算系统 Jank";
    }
    const auto finish_tool=[&](const char*id,const Tool& t){if(!caps_.tool||!metrics.contains(id))return;
        metrics[id]={{"mean",nullptr},{"min",nullptr},{"max",nullptr},{"count",t.eligible},{"unit","次"},{"aggregation","unique_classified_intervals_v1"},
        {"algorithm_version","perfcat_presented_jank_v1"},{"small_sample",t.eligible<100},{"valid_interval_count",t.valid},{"eligible_interval_count",t.eligible},
        {"event_count",t.eligible?json(t.events):json(nullptr)},{"event_ratio",value_or_null(t.eligible,t.eligible?100.0*t.events/t.eligible:0)},
        {"evaluation_coverage",value_or_null(t.valid,t.valid?100.0*t.eligible/t.valid:0)},{"evaluated_time_ns",std::to_string(t.time)},
        {"event_rate_per_10min",value_or_null(t.time,t.time?t.events*600e9/t.time:0)}};
    };finish_tool("tool_jank",jank_);finish_tool("tool_big_jank",big_);
    if(caps_.mapped&&caps_.validity){
        const auto algorithm=device_time_?frame_analysis_algorithm:"perfcat-analysis-v2";
        if(metrics.contains("frame_interval")){
            auto&m=metrics["frame_interval"];m["closed_interval_statistics_count"]=closed_.count;
            m["variance_ms2"]=value_or_null(closed_.count,closed_.count?closed_.m2/closed_.count:0);m["stddev_ms"]=value_or_null(closed_.count,closed_.count?std::sqrt(closed_.m2/closed_.count):0);
            m["statistics_algorithm"]=algorithm;m["delta_event_count"]=pairs_?json(delta_count_):json(nullptr);m["delta_comparable_pairs"]=pairs_;
            m["delta_event_rate_per_hour"]=value_or_null(delta_duration_,delta_duration_?delta_count_*3600e9/delta_duration_:0);
        }
        if(metrics.contains("fps")){
            auto&m=metrics["fps"];m["one_percent_low_fps"]=nullptr;m["one_percent_low_small_sample"]=closed_.count<100;m["one_percent_low_count"]=closed_.count;m["statistics_algorithm"]=algorithm;
            if(closed_.count&&low_intervals_.size()){
                const auto count=std::min<size_t>(low_intervals_.size(),static_cast<size_t>(std::ceil(closed_.count*.01)));
                const double sum=low_intervals_.largest_sum_ns(count)/1e6;if(sum>0)m["one_percent_low_fps"]=1000.0*count/sum;
            }
            Moments moments;std::vector<double> values;uint64_t previous=UINT64_MAX,previous_context=0,drops=0,pairs=0;double previous_fps=0;size_t below=0;
            const auto threshold=record_.value("statistics_thresholds",json::object()).value("fps_low",55.0);
            for(const auto&[k,b]:buckets_){const auto begin=origin_+k*1000000000ULL,end=begin+1000000000ULL;
                if(!encloses(ranges_,begin,end)||b.covered<1000000000ULL||b.mixed){previous=UINT64_MAX;continue;}
                const double fps=static_cast<double>(b.count);values.push_back(fps);moments.add(fps);below+=fps<threshold;
                if(previous!=UINT64_MAX&&previous+1==k&&previous_context==b.context){++pairs;drops+=previous_fps-fps>8;}
                previous=k;previous_fps=fps;previous_context=b.context;
            }
            std::sort(values.begin(),values.end());const auto count=values.size();
            m["min"]=count?json(values.front()):json(nullptr);m["max"]=count?json(values.back()):json(nullptr);m["fps_bucket_mean"]=count?json(moments.mean):json(nullptr);
            m["fps_curve_basis"]="complete_1s_presentation_count";m["captured_sample_count"]=m.value("count",json(0));m["count"]=count;m["sample_count_basis"]="complete_one_second_buckets";m["complete_one_second_buckets"]=count;
            m["fps_variance"]=value_or_null(count,count?moments.m2/count:0);m["fps_stddev"]=value_or_null(count,count?std::sqrt(moments.m2/count):0);
            m["fps_median"]=count?json(count%2?values[count/2]:(values[count/2-1]+values[count/2])/2):json(nullptr);m["fps_med_range"]=nullptr;
            if(count){auto quantile=[&](double p){return values[static_cast<size_t>(std::ceil(count*p))-1];};m["fps_interquartile_range"]=quantile(.75)-quantile(.25);m["fps_med_range"]=*fps_med_range(values);m["fps_med_range_definition"]="percentage_of_complete_1s_buckets_within_median_80_to_120_percent_inclusive_v1";}
            m["fps_low_threshold"]=threshold;m["fps_below_threshold_ratio"]=value_or_null(count,count?100.0*below/count:0);
            m["fps_drop_count"]=pairs?json(drops):json(nullptr);m["fps_drop_comparable_seconds"]=pairs;m["fps_drop_per_hour"]=value_or_null(pairs,pairs?drops*3600.0/pairs:0);
            m["stability_coverage"]=value_or_null(duration_,duration_?count*1e11/duration_:0);
        }
        if(metrics.contains("tool_jank")){
            auto&m=metrics["tool_jank"];m["stutter_time_ratio"]=value_or_null(eligible_time_,eligible_time_?100.0*stutter_time_/eligible_time_:0);
            m["stutter_evaluated_time_ns"]=std::to_string(eligible_time_);m["stutter_time_ns"]=std::to_string(stutter_time_);
            m["stutter_coverage"]=value_or_null(duration_,duration_?100.0*eligible_time_/duration_:0);m["small_jank_count"]=small_eligible_?json(small_count_):json(nullptr);
            m["small_jank_eligible_count"]=small_eligible_;m["statistics_algorithm"]=algorithm;
        }
        summary["statistics_algorithm"]=algorithm;
    }
    if(caps_.mapped){summary["uncertain_boundary_frames"]=uncertain_;summary["time_mapping_status"]="bounded_device_clock_mapping";}
    else summary["time_mapping_status"]="legacy_batch_receipt_time_full_record_only";
}
}
