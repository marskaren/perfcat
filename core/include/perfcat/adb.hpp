#pragma once
#include "common.hpp"
#include "process.hpp"
#include "collection_task.hpp"
#include <functional>
namespace perfcat {
bool deployment_in_use(const std::string&process_listing,const std::string&deployment);
class AdbStream {
 struct Impl;std::unique_ptr<Impl>impl_;
public:
 AdbStream(const std::string&serial,const std::vector<std::string>&remote_args,uint32_t handshake_timeout_ms=5000,std::function<bool()> cancelled={},uint16_t server_port=5037);
 ~AdbStream();
 bool read(std::vector<uint8_t>&bytes,uint32_t timeout_ms);
 bool write(const std::vector<uint8_t>&bytes);
 void terminate();
 bool exited()const;
 std::string error_text()const;
};
class Adb {
 fs::path exe_, frame_diagnostics_;
 std::shared_ptr<CollectionTask> task_;
public:
 explicit Adb(fs::path exe,fs::path diagnostics={}):exe_(std::move(exe)),frame_diagnostics_(std::move(diagnostics)){}
 const fs::path& frame_diagnostics()const{return frame_diagnostics_;}
 const fs::path& executable()const{return exe_;}
 Adb scoped(std::shared_ptr<CollectionTask>task)const{auto result=*this;result.task_=std::move(task);return result;}
 Adb cleanup_scope(uint64_t budget_ms=2000)const{auto task=task_?task_->child(task_->source+"_cleanup"):std::make_shared<CollectionTask>();task->deadline_ns=host_now_ns()+budget_ms*1000000ULL;return scoped(std::move(task));}
 Adb interruptible(std::function<bool()>cancelled)const{
  auto task=std::make_shared<CollectionTask>();auto parent=task_;
  if(parent){task->deployment=parent->deployment;task->costs=parent->costs;task->clocks=parent->clocks;task->source=parent->source;}
  task->parent_cancelled=[parent,cancelled=std::move(cancelled)]{return (cancelled&&cancelled())||(parent&&parent->expired());};
  return scoped(std::move(task));
 }
 const std::shared_ptr<CollectionTask>&task()const{return task_;}
 void check()const{if(task_)task_->check();}
 bool cancelled()const{return task_&&task_->expired();}
 void cost(const std::string&key,uint64_t amount=1)const{if(task_)task_->costs->add(task_->source,key,amount);}
 void stage(const std::string&phase,const std::string&status)const{if(task_)task_->costs->event(task_->source,phase,status);}
 std::string command(const std::vector<std::string>&args,uint32_t timeout=5000)const;
 std::string shell(const std::string&serial,const std::vector<std::string>&args,uint32_t timeout=5000)const;
 json devices()const;
 json logical_devices()const;
 json battery_api(const std::string&serial,const fs::path&apk,bool install,const std::shared_ptr<std::atomic_bool>&cancel)const;
 json identity(const std::string&serial)const;
 json recover_target(const json&previous)const;
 json wireless(const std::string&operation,const json&payload,const std::shared_ptr<std::atomic_bool>&cancel)const;
 json apps(const std::string&serial,bool include_system=false)const;
 json target(const std::string&serial,const std::string&package,bool require_running=true,const std::string& pid={},const json& expected_candidate=nullptr)const;
 json watch_target(const json&previous)const;
 json recheck_target(const json&previous)const;
 std::string component_hash(const fs::path&helper)const;
 std::string deploy(const std::string&serial,const std::string&session,const fs::path&helper,const std::string&boot={})const;
 void cleanup(const std::string&serial,const std::string&session)const;
 bool cleanup_if_inactive(const std::string&serial,const std::string&deployment)const;
 static void validate_token(const std::string&s,bool package=false);
};
}
