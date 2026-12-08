#pragma once
#include "common.hpp"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>

namespace perfcat {
class WakeSignal {
 mutable std::mutex mutex_;
 std::condition_variable cv_;
 uint64_t seq_=0;
public:
 uint64_t snapshot()const{std::lock_guard lock(mutex_);return seq_;}
 void notify(){{std::lock_guard lock(mutex_);++seq_;}cv_.notify_all();}
 bool wait_until_or_change(uint64_t observed_seq,uint64_t deadline_host_ns){
  std::unique_lock lock(mutex_);
  if(seq_!=observed_seq)return true;
  const auto now=host_now_ns();
  if(deadline_host_ns<=now)return false;
  return cv_.wait_for(lock,std::chrono::nanoseconds(deadline_host_ns-now),[&]{return seq_!=observed_seq;});
 }
};

// Counters describe actual work, never command arguments (which may contain
// device identifiers or API tokens). Shared by the consumers of one operation.
class CollectionCosts {
 mutable std::mutex mutex_;
 json counters_=json::object(),events_=json::array();
public:
 void add(const std::string&source,const std::string&key,uint64_t amount=1){
  std::lock_guard lock(mutex_);auto&value=counters_[source][key];
  value=(value.is_number_unsigned()?value.get<uint64_t>():0)+amount;
 }
 void event(const std::string&source,const std::string&phase,const std::string&status,uint64_t at=0){
  std::lock_guard lock(mutex_);
  if(events_.size()<256)events_.push_back({{"source",source},{"phase",phase},{"status",status},{"host_ns",dec(at?at:host_now_ns())}});
 }
 json snapshot()const{std::lock_guard lock(mutex_);return {{"counters",counters_},{"events",events_}};}
};

struct CollectionClockCache {
 std::mutex mutex;
 std::atomic<uint64_t> epoch{0};
 std::map<std::string,uint64_t> key_epochs;
 std::map<std::string,json> mappings;
};
struct FrameReadHint {
 std::string adapter;
 std::string owner_evidence;
 std::string layer_name;
 uint64_t layer_id{};
 uint64_t observed_host_ns{};
};
struct DeploymentCache {
 std::mutex mutex;
 std::map<std::string,std::string> verified_components;
 std::map<std::string,bool> hardlink_denied;
 std::map<std::string,json> helper_capabilities;
 std::map<std::string,FrameReadHint> frame_hints;
};
struct LocalHashCache {
 std::mutex mutex;
 struct Entry {std::string hash;uintmax_t size{};fs::file_time_type modified{};};
 std::map<fs::path,Entry> entries;
};
struct CollectionTask {
 std::shared_ptr<DeploymentCache> deployment=std::make_shared<DeploymentCache>();
 std::shared_ptr<LocalHashCache> local_hashes=std::make_shared<LocalHashCache>();
 std::atomic<bool> cancelled{false};
 std::atomic<uint64_t> deadline_ns{0};
 std::function<bool()> parent_cancelled;
 std::shared_ptr<CollectionCosts> costs=std::make_shared<CollectionCosts>();
 std::shared_ptr<CollectionClockCache> clocks=std::make_shared<CollectionClockCache>();
 std::string source="device";
 bool expired(uint64_t now=0)const{
  if(cancelled||(parent_cancelled&&parent_cancelled()))return true;
  auto deadline=deadline_ns.load();return deadline&&(now?now:host_now_ns())>=deadline;
 }
 void check()const{
  if(cancelled||(parent_cancelled&&parent_cancelled()))throw Error("cancelled","采集准备已取消");
  auto deadline=deadline_ns.load();if(deadline&&host_now_ns()>=deadline)throw Error("operation_deadline","采集准备已达到截止时间");
 }
 // The child's deadline is independent. A source that has started may clear
 // its own preparation deadline without extending another source's budget.
 std::shared_ptr<CollectionTask> child(const std::string&name,uint64_t deadline=0){
  auto value=std::make_shared<CollectionTask>();value->deployment=deployment;value->local_hashes=local_hashes;value->costs=costs;value->clocks=clocks;value->source=name;value->deadline_ns=deadline;return value;
 }
};
}
