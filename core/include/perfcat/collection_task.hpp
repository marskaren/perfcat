#pragma once
#include "common.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>

namespace perfcat {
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
 std::timed_mutex mutex;
 std::map<std::string,json> mappings;
};
struct DeploymentCache {
 std::mutex mutex;
 struct LocalFile {std::string hash;uintmax_t size{};fs::file_time_type modified{};};
 std::map<fs::path,LocalFile> local_hashes;
 std::map<std::string,std::string> verified_components;
};
struct CollectionTask {
 std::shared_ptr<DeploymentCache> deployment=std::make_shared<DeploymentCache>();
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
  auto value=std::make_shared<CollectionTask>();value->deployment=deployment;value->costs=costs;value->clocks=clocks;value->source=name;value->deadline_ns=deadline;return value;
 }
};
}
