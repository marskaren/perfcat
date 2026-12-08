#pragma once
#include "common.hpp"
#include <deque>
#include <functional>
namespace perfcat {
inline constexpr uint64_t frame_stop_budget_ns=2000000000ULL;
// Shared by the producer and each ADB read, so stopping also bounds an in-flight
// read. A terminal boundary read is evidence only; it never moves the cutoff.
struct FrameStop {
 std::atomic<uint64_t> cutoff{0};std::atomic<bool> abort{false};
 bool expired(uint64_t now)const{auto at=cutoff.load();return abort||(at&&now>=at+frame_stop_budget_ns);}
 uint64_t retry_at(uint64_t now,uint64_t before,uint64_t through)const{
  auto at=cutoff.load();return at&&through==before?std::min<uint64_t>(now+80000000ULL,at+frame_stop_budget_ns):now;
 }
 void request(uint64_t at){uint64_t empty=0;cutoff.compare_exchange_strong(empty,at);}
};
class FrameDelivery {
 struct Pending{uint64_t received;json raw;};
 std::deque<Pending> pending_,classification_;
 uint64_t batch_id_=0;
 bool classified_;uint64_t through_=0,received_=0,delivered_=0;
public:
 explicit FrameDelivery(bool classified):classified_(classified){}
 void enable_classification(){classified_=true;}
 void accept(json raw,uint64_t now){
  if(!raw.value("gap",false)&&raw.value("window",json(nullptr)).is_object()&&!raw.value("context_baseline",false)){
   auto end=static_cast<int64_t>(number(raw["window"],"end_ns"))+std::stoll(raw.at("clock_mapping").at("offset_lower_ns").get<std::string>());
   if(end>0)through_=std::max(through_,static_cast<uint64_t>(end));
  }
  if(classified_&&raw.value("window",json(nullptr)).is_object()&&!raw.value("gap",false)&&!raw.at("new_presented_ns").empty())raw["classification_batch"]=dec(++batch_id_);
  raw["producer_received_host_ns"]=dec(now);received_+=raw.at("new_presented_ns").size();pending_.push_back({now,std::move(raw)});
 }
 uint64_t through()const{return through_;}
 bool closed(uint64_t cutoff)const{return through_>=cutoff;}
 bool empty()const{return pending_.empty()&&classification_.empty();}
 void flush(uint64_t now,uint64_t cutoff,bool final,const std::function<void(json&)>&annotate,const std::function<void(json)>&emit,const std::function<void(json)>&revise){
  while(!pending_.empty()){
   auto item=std::move(pending_.front());pending_.pop_front();auto&raw=item.raw;
   if(cutoff){raw["stop_cutoff_host_ns"]=dec(cutoff);raw["stop_read_kind"]=number(raw,"read_start_host_ns")>=cutoff?"boundary_closure":"in_flight";}
   if(raw.contains("classification_batch")){
    json target={{"classification_batch",raw["classification_batch"]},{"clock_mapping",raw.at("clock_mapping")},{"layer_name",raw.value("layer_name","")},{"new_presented_ns",raw.at("new_presented_ns")}};
    if(raw.contains("batch_clock_bounds"))target["batch_clock_bounds"]=raw.at("batch_clock_bounds");
    classification_.push_back({item.received,std::move(target)});
   }
   delivered_+=raw.at("new_presented_ns").size();emit(std::move(raw));
  }
  while(!classification_.empty()&&(final||now>=classification_.front().received+750000000ULL)){
   auto item=std::move(classification_.front());classification_.pop_front();annotate(item.raw);
   item.raw["classification_wait_status"]=now>=item.received+750000000ULL?"elapsed":"stop_deadline";
   revise(std::move(item.raw));
  }
 }
 json receipt(uint64_t cutoff,uint64_t now)const{return {{"cutoff_host_ns",dec(cutoff)},{"raw_received_frames",received_},{"raw_delivered_frames",delivered_},{"pending_batches",pending_.size()+classification_.size()},{"confirmed_through_host_ns",dec(through_)},{"boundary_closed",cutoff?json(closed(cutoff)):json(nullptr)},{"completed_host_ns",dec(now)}};}
};
}
