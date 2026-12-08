#include "perfcat/jank.hpp"
#include <algorithm>
#include <limits>
namespace perfcat {
json tool_jank_definition(){return {{"algorithm_version",tool_jank_algorithm},{"relative_rule","3*T > 2*sum(previous_3_intervals)"},{"jank_threshold_ns",{{"numerator","1000000000"},{"denominator","12"}}},{"big_jank_threshold_ns","125000000"},{"comparison","strict_greater"},{"warmup_intervals",3},{"frame_population","presented_surfaceflinger_layer"},{"rolling_window_ns","1000000000"},{"rolling_max_intervals",4096}};}
bool tool_jank_status_valid(const std::string&s){return s=="classified"||s=="warmup"||s=="condition_boundary"||s=="unverified_continuity"||s=="invalid_input"||s=="not_applicable"||s=="duplicate"||s=="queue_overflow"||s=="recovery_dependency_missing";}
void ToolJankClassifier::reset(const std::string&reason){++epoch_;last_=0;context_.clear();history_.clear();rolling_.clear();reset_reason_=reason;}
json ToolJankClassifier::push(uint64_t t,bool continuous,const std::string&context,bool boundary,bool applicable){
 json out={{"tool_jank",nullptr},{"tool_big_jank",nullptr},{"tool_jank_prev3_sum_ns",nullptr}};
 auto result=[&](const std::string&status){out["tool_jank_epoch"]=dec(epoch_);out["tool_jank_status"]=status;return out;};
 if(!t||t>=uint64_t(INT64_MAX)){reset("invalid_input");return result("invalid_input");}
 if(last_&&t==last_)return result("duplicate");
 if(last_&&t<last_){reset("invalid_input");return result("invalid_input");}
 if(continuous&&last_&&applicable&&t-last_<=uint64_t(INT64_MAX)/12)++valid_;
 const bool changed=!context_.empty()&&context_!=context;
 if(boundary||changed){reset("condition_boundary");last_=t;context_=context;return result("condition_boundary");}
 if(!applicable){reset("not_applicable");last_=t;context_=context;return result("not_applicable");}
 if(!continuous||!last_){if(last_)reset();last_=t;context_=context;return result(reset_reason_);}
 const auto previous=last_,delta=t-last_;last_=t;context_=context;
 if(delta>uint64_t(INT64_MAX)/12){reset("invalid_input");return result("invalid_input");}
 if(history_.size()<3){history_.push_back(delta);return result("warmup");}
 uint64_t sum=0;for(auto value:history_){if(value>uint64_t(INT64_MAX)/2-sum){reset("invalid_input");return result("invalid_input");}sum+=value;}
 const bool relative=3*delta>2*sum,jank=relative&&12*delta>1000000000ULL,big=relative&&delta>125000000ULL;
 // Integer timestamps use (previous,t] => [previous+1,t+1), so the most
 // recently closed presentation belongs to W=t+1 without a fabricated tail.
 const auto window_end=t+1,window_start=window_end>1000000000ULL?window_end-1000000000ULL:0;
 while(!rolling_.empty()&&rolling_.front().end<=window_start)rolling_.pop_front();
 if(rolling_.size()>=4096){reset("queue_overflow");last_=t;context_=context;return result("queue_overflow");}
 rolling_.push_back({previous+1,t+1,jank,big});history_.pop_front();history_.push_back(delta);
 ++eligible_;jank_+=jank;big_+=big;evaluated_+=delta;
 out["tool_jank"]=jank;out["tool_big_jank"]=big;out["tool_jank_prev3_sum_ns"]=dec(sum);return result("classified");
}
json ToolJankClassifier::metric(bool big)const{
 const auto count=big?big_:jank_;
 bool full=false;uint64_t hits=0,begin=0,end=0;
 if(!rolling_.empty()){
  end=rolling_.back().end;begin=end>1000000000ULL?end-1000000000ULL:0;
  full=end>=1000000000ULL&&rolling_.front().begin<=begin;
  auto previous=rolling_.front().begin;
  for(const auto&i:rolling_){if(i.begin!=previous)full=false;previous=i.end;if(i.end-1>=begin&&(big?i.big:i.jank))++hits;}
 }
 return {{"value",full?json(hits):json(nullptr)},{"window_start_device_ns",end?json(dec(begin)):json(nullptr)},{"window_end_device_ns",end?json(dec(end)):json(nullptr)},{"window_complete",full},{"display_status",full?"complete":history_.size()<3?"warmup":"window_accumulating"},{"algorithm_version",tool_jank_algorithm},{"event_count",eligible_?json(count):json(nullptr)},{"eligible_interval_count",eligible_},{"valid_interval_count",valid_},{"event_ratio",eligible_?json(100.0*count/eligible_):json(nullptr)},{"evaluation_coverage",valid_?json(100.0*eligible_/valid_):json(nullptr)},{"evaluated_time_ns",dec(evaluated_)},{"event_rate_per_10min",evaluated_?json(count*600e9/evaluated_):json(nullptr)}};
}
void ToolJankSummary::add(bool valid,const json&classification,uint64_t end,uint64_t interval){
 if(end<from_||end>=to_||!valid)return;
 ++valid_;if(!classification.is_boolean()||!interval||interval>end)return;
 ++eligible_;events_+=classification.get<bool>();
 auto lo=std::max(from_,end-interval),hi=std::min(to_,end);
 lo=std::max(lo,union_end_);if(hi>lo)time_+=hi-lo;union_end_=std::max(union_end_,hi);
}
json ToolJankSummary::finish()const{return {{"mean",nullptr},{"min",nullptr},{"max",nullptr},{"count",eligible_},{"unit","次"},{"aggregation","unique_classified_intervals_v1"},{"algorithm_version",tool_jank_algorithm},{"small_sample",eligible_<100},{"valid_interval_count",valid_},{"eligible_interval_count",eligible_},{"event_count",eligible_?json(events_):json(nullptr)},{"event_ratio",eligible_?json(100.0*events_/eligible_):json(nullptr)},{"evaluation_coverage",valid_?json(100.0*eligible_/valid_):json(nullptr)},{"evaluated_time_ns",dec(time_)},{"event_rate_per_10min",time_?json(events_*600e9/time_):json(nullptr)}};}
}
