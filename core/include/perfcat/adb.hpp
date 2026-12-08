#pragma once
#include "common.hpp"
#include "process.hpp"
#include "collection_task.hpp"
#include <functional>
#include <optional>
namespace perfcat {
enum class CleanupOutcome { absent, removed, in_use, unverified };
bool deployment_in_use(const std::string&process_listing,const std::string&deployment,const std::string&self_pid={});
struct ShellV2Result {
 std::string out, err;
 int exit_code = -1;
 bool timed_out = false;
 bool fallback_allowed = false;
 std::string error_code, error_message;
};
struct ShellResult {
 std::string out, err;
 int exit_code = -1;
 bool used_smart_socket = false;
};
struct AdbEndpoint {
 std::string host = "localhost";
 uint16_t port = 5037;
 bool supported_tcp = true;
 std::string unsupported_spec;
};
bool adb_wait_bounded(std::function<bool()> work,uint64_t deadline_ns,const std::function<bool()>& cancelled,bool& was_cancelled,bool& was_timeout);
ShellV2Result adb_shell_v2(const std::string&serial,const std::string&command,uint32_t timeout_ms,uint16_t server_port,std::function<bool()> cancelled={},size_t max_bytes=4*1024*1024,const std::string&server_host="localhost");
class AdbStream {
 struct Impl;std::unique_ptr<Impl>impl_;
public:
 AdbStream(const std::string&serial,const std::vector<std::string>&remote_args,uint32_t handshake_timeout_ms=5000,std::function<bool()> cancelled={},uint16_t server_port=5037,const std::string&server_host="localhost");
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
 std::optional<uint16_t> smart_socket_port_;
 std::string smart_socket_host_="localhost";
 std::string unsupported_endpoint_;
public:
 explicit Adb(fs::path exe,fs::path diagnostics={},std::optional<uint16_t> smart_socket_port=std::nullopt,std::string smart_socket_host="localhost",std::string unsupported_endpoint={})
  :exe_(std::move(exe)),frame_diagnostics_(std::move(diagnostics)),smart_socket_port_(smart_socket_port),smart_socket_host_(smart_socket_host.empty()?"localhost":std::move(smart_socket_host)),unsupported_endpoint_(std::move(unsupported_endpoint)){}
 static AdbEndpoint default_adb_endpoint();
 static uint16_t default_adb_server_port();
 const fs::path& frame_diagnostics()const{return frame_diagnostics_;}
 const fs::path& executable()const{return exe_;}
 std::optional<uint16_t> smart_socket_port()const{return smart_socket_port_;}
 const std::string& unsupported_endpoint()const{return unsupported_endpoint_;}
 void check_endpoint()const{if(!unsupported_endpoint_.empty())throw Error("adb_endpoint_unsupported","不支持当前 ADB_SERVER_SOCKET 配置: "+unsupported_endpoint_);}
 const std::string& stream_host()const{check_endpoint();return smart_socket_host_;}
 uint16_t stream_port()const{check_endpoint();return smart_socket_port_.value_or(default_adb_server_port());}
 std::vector<std::string> with_endpoint_args(std::vector<std::string> args)const{
  check_endpoint();
  if(!smart_socket_port_.has_value())return args;
  std::vector<std::string> full;full.reserve(args.size()+2);
  const std::string h=(smart_socket_host_.find(':')!=std::string::npos&&!smart_socket_host_.starts_with('['))?("["+smart_socket_host_+"]"):smart_socket_host_;
  full.push_back("-L");full.push_back("tcp:"+h+":"+std::to_string(*smart_socket_port_));
  full.insert(full.end(),std::make_move_iterator(args.begin()),std::make_move_iterator(args.end()));
  return full;
 }
 Adb with_smart_socket(uint16_t port,std::string host="localhost")const{auto result=*this;result.smart_socket_port_=port;result.smart_socket_host_=host.empty()?"localhost":std::move(host);result.unsupported_endpoint_.clear();return result;}
 Adb without_smart_socket()const{auto result=*this;result.smart_socket_port_.reset();return result;}
 Adb scoped(std::shared_ptr<CollectionTask>task)const{auto result=*this;result.task_=std::move(task);return result;}
 Adb cleanup_scope(uint64_t budget_ms=2000)const{auto task=task_?task_->child(task_->source+"_cleanup"):std::make_shared<CollectionTask>();task->deadline_ns=host_now_ns()+budget_ms*1000000ULL;return scoped(std::move(task));}
 Adb interruptible(std::function<bool()>cancelled)const{
  auto task=std::make_shared<CollectionTask>();auto parent=task_;
  if(parent){task->deployment=parent->deployment;task->local_hashes=parent->local_hashes;task->costs=parent->costs;task->clocks=parent->clocks;task->source=parent->source;}
  task->parent_cancelled=[parent,cancelled=std::move(cancelled)]{return (cancelled&&cancelled())||(parent&&parent->expired());};
  return scoped(std::move(task));
 }
 const std::shared_ptr<CollectionTask>&task()const{return task_;}
 void check()const{if(task_)task_->check();}
 bool cancelled()const{return task_&&task_->expired();}
 void cost(const std::string&key,uint64_t amount=1)const{if(task_)task_->costs->add(task_->source,key,amount);}
 void stage(const std::string&phase,const std::string&status)const{if(task_)task_->costs->event(task_->source,phase,status);}
 std::string command(const std::vector<std::string>&args,uint32_t timeout=5000)const;
 ShellResult shell_detailed(const std::string&serial,const std::vector<std::string>&args,uint32_t timeout=5000)const;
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
 json watch_target_light(const json&previous)const;
 json recheck_target(const json&previous)const;
 std::string component_hash(const fs::path&helper)const;
 std::string deploy(const std::string&serial,const std::string&session,const fs::path&helper,const std::string&boot={})const;
 CleanupOutcome cleanup_outcome(const std::string&serial,const std::string&deployment,bool expect_frametimeline=false,const std::string&expected_boot_id={},const std::string&expected_hardware_serial={})const;
 void cleanup(const std::string&serial,const std::string&session,bool expect_frametimeline=false,const std::string&expected_boot_id={},const std::string&expected_hardware_serial={})const;
 CleanupOutcome cleanup_if_inactive_outcome(const std::string&serial,const std::string&deployment,bool expect_frametimeline=false,const std::string&expected_boot_id={},const std::string&expected_hardware_serial={})const;
 bool cleanup_if_inactive(const std::string&serial,const std::string&deployment,bool expect_frametimeline=false,const std::string&expected_boot_id={},const std::string&expected_hardware_serial={})const;
 static void validate_token(const std::string&s,bool package=false);
};
}
