#pragma once
#include "common.hpp"
#include "report_selection.hpp"
#include "report_observer.hpp"
#include "power.hpp"
#include <map>
#include <span>
namespace perfcat {
class SampleAccumulator {
  struct Metric {double weighted_sum{},weight{},min{},max{};size_t count{};std::string unit,label,parent,health,id;json last=nullptr;std::optional<double>held;uint64_t held_at{},held_ttl=3000000000ULL;bool group{},numeric{};json details=json::array();uint64_t details_at{};};
 std::map<std::string,Metric>metrics_;
 uint64_t from_{},to_{UINT64_MAX};size_t rows_{};
 std::optional<report::Ranges> selection_;
 SampleObserver*observer_{};
 PowerAccumulator power_;
 bool selected(uint64_t at)const{return selection_?report::contains(*selection_,at):at>=from_&&at<to_;}
 uint64_t selected_time(uint64_t begin,uint64_t end)const{return selection_?report::overlap(*selection_,begin,end):end>begin?end-begin:0;}
 uint64_t fps_frames_{},fps_effective_ns_{},clock_error_ns_{};bool mapped_fps_=false;
 void hold_until(Metric& metric,uint64_t end);
public:
 explicit SampleAccumulator(uint64_t from=0,uint64_t to=UINT64_MAX):from_(from),to_(to),power_(from,to){}
 explicit SampleAccumulator(report::Ranges ranges):selection_(report::normalize(std::move(ranges))),power_(*selection_){from_=selection_->empty()?0:selection_->front().begin;to_=selection_->empty()?0:selection_->back().end;}
 void bound_end(uint64_t to){to_=to;power_.bound_end(to);}
 void observe(SampleObserver*observer){observer_=observer;}
 void add(const json&sample,std::span<const uint64_t> presentations={});
 json finish(const json&record);
};
json summarize(const std::vector<json>& samples,const json& record);
}
