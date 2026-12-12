#pragma once
#include "helper_client.hpp"
#include "storage.hpp"
#include "frame_collector.hpp"
#include "comparison.hpp"
#include "health.hpp"
#include "jank.hpp"
#include "attachments.hpp"
#include "frame_metrics.hpp"
#include "frame_time.hpp"
#include "power.hpp"
#ifdef PERFCAT_BUILD_EXPORT
#include "export_jobs.hpp"
#include "archive_jobs.hpp"
#endif
#include <deque>
#include <future>
#include <atomic>
#include <unordered_map>
namespace perfcat {
class Coordinator {
 friend struct CoordinatorTestAccess;
public:
 using Output=std::function<void(json)>;
 Coordinator(fs::path data,fs::path adb,fs::path helper,Output output,fs::path reports_directory = {},std::optional<uint16_t> smart_socket_port = std::nullopt,std::string smart_socket_host = "localhost",std::string unsupported_adb_endpoint = {});
 ~Coordinator();
 void command(const json&command);
 void tick(uint64_t now=0);
 json snapshot()const;
 json hello()const;
 bool shutdown_requested()const{return shutdown_;}
 uint64_t wake_snapshot()const{return wake_->snapshot();}
 void wake(){wake_->notify();}
 std::shared_ptr<WakeSignal> wake_signal()const{return wake_;}
 bool wait_for_wake(uint64_t observed_seq,uint64_t deadline_host_ns){return wake_->wait_until_or_change(observed_seq,deadline_host_ns);}
 uint64_t next_deadline_ns(uint64_t now)const;
 json export_snapshot()const;
 json archive_snapshot()const;
 void input_closed();
private:
 struct Input;
 void persist_stopping();
 void note_storage_failure(const std::exception&);
 void submit_report(const json&,json);
 void handle_target(const json&,const std::string&,const json&,uint64_t);
 void handle_session(const json&,const std::string&,const json&,uint64_t);
 void handle_history(const json&,const std::string&,const json&,uint64_t);
 void handle_report(const json&,const std::string&,const json&,uint64_t);
 bool handle_wireless(const json&,const std::string&,const json&,uint64_t);
 bool handle_conditions_commands(const json&,const std::string&,const json&,uint64_t);
 bool handle_workspace(const json&,const std::string&,const json&,uint64_t);
 bool handle_attachments(const json&,const std::string&,const json&,uint64_t);
 bool handle_maintenance_commands(const json&,const std::string&,const json&,uint64_t);
 Storage storage_;Adb adb_;fs::path helper_path_;Output output_;fs::path reports_directory_;
 std::string instance_=unique_id();uint64_t revision_=0,generation_=0,event_seq_=0;
 std::string selected_serial_;
 json target_observation_={{"transport","unknown"},{"process_alive",nullptr},{"source","none"},{"observed_host_ns","0"}};
 void observe_target(json evidence,uint64_t now,bool persist=true);void target_error(const std::string&code,uint64_t now);
 json pending_process_choices_=nullptr;
 json target_=nullptr,capabilities_=json::array(),session_=nullptr,metrics_=json::object(),diagnostics_=json::array(),probe_hello_;
 std::string lifecycle_="idle",persistence_="none",settlement_="none",integrity_="unknown",cleanup_="not_required";
 uint64_t baseline_grace_until_=0,start_request_=0,start_actual_=0,last_observation_=0,waiting_since_=0,stop_at_=0,probe_at_=0,last_push_=0,last_valid_until_=0,sequence_=0,suspend_epoch_=0,replay_barrier_floor_ns_=0,max_readiness_obs_ns_=0;
 uint64_t recovery_first_=0,recovery_seq_=0;std::string recovery_metric_;
 bool shutdown_=false,suspended_=false,stop_barrier_=false,first_committed_=false,draining_=false,rebinding_=false,target_identity_verified_=true,probe_timeout_sent_=false,cleanup_timeout_sent_=false;
 std::shared_ptr<DeploymentCache> shared_deployment_=std::make_shared<DeploymentCache>();
 std::shared_ptr<CollectionClockCache> shared_clocks_=std::make_shared<CollectionClockCache>();
 std::shared_ptr<WakeSignal> wake_=std::make_shared<WakeSignal>();
 std::shared_ptr<CollectionTask> new_task(const std::string&source,uint64_t deadline=0)const;
 void clear_clock_cache();
 void refresh_capabilities_from_batch(const json&values,uint64_t now,bool frame_batch=false,bool frame_complete=false,bool frame_query_healthy=false,bool frame_not_applicable=false);
 std::set<std::string>selected_;
 std::set<std::string>stop_sources_;
 json last_frame_clock_=nullptr;
 std::set<std::string>ready_metrics_;
 std::optional<CpuReading>previous_;json helper_hello_;
 std::optional<PowerAccumulator>power_live_;
 json previous_network_=nullptr;uint64_t previous_network_ns_=0,previous_network_boot_ns_=0;
 std::unique_ptr<HelperRun>probe_;
 struct ResourceRun {std::unique_ptr<HelperRun>run;std::set<std::string>metrics;std::shared_ptr<CollectionTask>task;std::string deployment;uint64_t attempt=0;};
 std::map<std::string,ResourceRun>resources_;
 std::map<std::string,uint64_t>source_attempts_;
 std::shared_ptr<CollectionTask>frame_task_,probe_task_;
 uint64_t frame_attempt_=0;
 std::unique_ptr<FrameRun>frames_;
 std::unique_ptr<AttachmentRun>attachments_;
 bool probe_helper_done_=false,probe_frame_done_=false,frame_ready_=false;
 ToolJankClassifier tool_jank_;
 FrameTimeAxis frame_time_axis_;
 std::optional<ToolJankSummary> tool_jank_live_,tool_big_jank_live_;
 struct PendingClassification {
  uint64_t sequence,segment,observed,device;
  std::set<std::string> timestamps;
  std::string capture_phase;
 };
 struct DeferredClassification {
  PendingClassification pending;
  json revision;
  uint64_t received_ns=0;
 };
 std::map<uint64_t,PendingClassification> pending_classifications_;
 std::deque<DeferredClassification> deferred_system_jank_;
 std::set<std::string> session_classified_jank_timestamps_;
 void commit_frame_classification(PendingClassification pending,const json&revision,uint64_t now);
 void frame_classification(const json&revision,uint64_t received);
 uint64_t last_frame_ns_=0,frame_segment_=0,last_frame_host_ns_=0;
 json frame_capability_=nullptr;
 json select_target_candidates_=json::array();
#ifdef PERFCAT_BUILD_EXPORT
 std::unique_ptr<ExportJobs>exports_;
 std::unique_ptr<ArchiveJobs>archives_;
 json last_export_snapshot_=json::array();uint64_t export_tick_at_=0;
 json last_archive_snapshot_=json::array();
 bool export_pressure_=false,pressure_violation_=false,export_preparing_=false;uint64_t pressure_check_at_=0;
#endif
 std::optional<json>probe_command_;
 json start_operation_=nullptr,start_command_=nullptr;
 std::shared_ptr<CollectionTask>start_task_;
 static constexpr size_t prep_max_events_per_source=64;
 static constexpr size_t prep_max_bytes_per_source=2*1024*1024;
 static constexpr size_t prep_max_total_bytes=8*1024*1024;
 struct BufferedEvent {std::string kind;json data;uint64_t received_ns=0,source_seq=0;size_t approx_bytes=0;};
 struct PreparingSource {
  std::set<std::string>metrics;
  std::unique_ptr<HelperRun>probe;
  std::unique_ptr<FrameRun>frame_run;
  std::shared_ptr<CollectionTask>task;
  json result=nullptr;
  std::string deployment;
  uint64_t attempt=0,started_ns=0,last_source_seq=0;
  bool basic_frame_verified=false,buffer_overflowed=false,deadline_handled=false;
  std::set<std::string>classified_frame_timestamps;
  std::deque<BufferedEvent>buffer;
  size_t buffer_bytes=0;
  void stop(){if(task)task->cancelled=true;if(probe)probe->stop();if(frame_run)frame_run->stop();}
 };
 std::map<std::string,PreparingSource>preparing_sources_;
 std::map<std::string,std::string>promoted_prep_owners_;
 std::set<std::string>pending_system_jank_timestamps_;
 uint64_t pending_system_jank_started_ns_=0;
 bool start_target_pending_=false,promoted_checking_deadline_handled_=false,battery_api_unavailable_=false;
 std::map<std::string,std::string> pending_power_reasons_;
 bool operation_active()const;
 json operation_snapshot(uint64_t now)const;
 size_t total_prep_buffer_bytes()const;
 bool buffer_prep_event(const std::string&group,PreparingSource&source,std::string kind,json data,uint64_t received_ns,uint64_t source_seq,uint64_t now);
 struct FieldEvalResult {std::set<std::string>newly_supported,newly_unsupported;bool any_supported=false,any_checking=false;};
 FieldEvalResult evaluate_resource_fields(const std::set<std::string>&ids,const json&raw,uint64_t now);
 void evaluate_prep_helper_sample(const std::string&group,const json&raw,uint64_t now);
 void admit_pending_resource_metrics(const json&raw,uint64_t now);
 void finalize_pending_power_api_unavailable(const std::string&fallback_reason,uint64_t now);
 void promote_preparing_source(const std::string&group,uint64_t now);
 bool pending_system_jank()const;
 void admit_pending_system_jank(uint64_t now);
 void resolve_pending_system_jank_unavailable(const std::string&reason,bool transient,uint64_t now);
 void record_operation_deployment(const std::string&group,uint64_t attempt,const std::string&deployment,bool expect_ft,const std::set<std::string>&metrics,uint64_t now);
 void settle_operation_deployment_cleanup(const std::string&group,uint64_t generation,uint64_t attempt,const std::string&deployment,const std::string&result);
 void prepare_start_tick(uint64_t now);
 void prepare_start_sources();
 void source_prepared(const std::string&source,const json&capabilities);
 bool prepare_event(const Input&event,uint64_t now);
 void fail_start(const std::string&status,const std::string&reason,uint64_t now);
 void advance_start();
 void prepare_cleanup(const std::string&source,const std::string&result);
 void persist_operation();
 void create_session(const json&command);
 void source_failure(const std::string&source,const std::string&code,const std::string&reason,uint64_t now,bool terminal);
 void source_recovered(const std::string&source,uint64_t now);
 std::unordered_map<std::string,json>replies_;
 std::unordered_map<std::string,std::shared_ptr<std::atomic_bool>>queries_;
 std::unordered_map<std::string,std::shared_ptr<std::atomic_bool>>wireless_jobs_;
 struct Pending {json command;std::string kind;uint64_t generation;std::future<json>future;std::future<void>worker{};uint64_t suspend_epoch=0;};std::vector<Pending>pending_;
 json final_summary_record_=nullptr;
 std::shared_ptr<std::atomic_bool>final_summary_cancel_;
 void cancel_final_summary();void refresh_final_summary();void accept_final_summary(const json&record,const json&metrics,uint64_t generation);
 bool maintenance_busy_=false,recovery_pending_=false;json maintenance_jobs_=json::array();
 json conditions_payload(const json&payload,uint64_t now)const;
 void accept_conditions(const json&condition);
 std::deque<json>conditions_;std::string last_frame_condition_id_;
 HealthTracker health_;void health_events(json events,uint64_t now);void poll_health(uint64_t now);
 json open_frame_event_=nullptr;uint64_t last_presented_host_ns_=0;void frame_tail(uint64_t now,bool final=false);
 struct Input{std::string owner,kind;uint64_t generation;json data;uint64_t received_ns;};mutable std::mutex queue_mutex_;std::deque<Input>queue_;bool overflow_=false;
 json rebind_target_=nullptr;uint64_t target_watch_at_=0,target_watch_full_at_=0,rebind_not_before_=0;
 bool target_watch_busy_=false;uint64_t target_watch_next_=0,target_watch_sequence_=0,target_watch_accepted_=0;unsigned target_watch_failures_=0;
 std::shared_ptr<CollectionTask> target_watch_task_;
 void enqueue(std::string owner,std::string kind,uint64_t generation,json data);
 bool persist_session(uint64_t now);void storage_failed(const std::exception&error,uint64_t now);
 void cleanup_result(const std::string&source,uint64_t generation,const std::string&result);
 std::map<std::string,std::string> cleanup_tasks_,cleanup_deployments_;
 std::map<std::string,bool> cleanup_expect_ft_;
 struct CleanupRetry{std::string record,source,serial,deployment;uint64_t generation{},next{};std::string operation_instance;bool expect_frametimeline=false;std::string operation_id,task_key,boot_id,hardware_serial;};
 std::vector<CleanupRetry>cleanup_retries_;bool cleanup_retry_busy_=false;
 void enqueue_cleanup_retry(CleanupRetry entry);
 void retry_cleanup(uint64_t now);void accept_cleanup(const json&receipt,uint64_t now);
 void emit();void response(const json&command,json result);void failure(const json&command,const Error&error);
 void require_revision(const json&command);void start(const json&command);void stop(const std::string&reason,uint64_t now);void finish();
 void helper_event(const Input&event,uint64_t now);void sample(json raw,uint64_t now);void probe_result(const json&raw);void async(const json&command,std::string kind,std::function<json()>work);
 void frame_sample(json raw,uint64_t now);void finish_probe();void launch_collectors(bool recovering=false);
 bool startup_ready()const;
 bool startup_metric_ready(const std::string&id)const;
 json startup_status(uint64_t now)const;
 void begin_measurement(uint64_t now,bool grace_expired=false);
 void inspect_target(const json&target,uint64_t now);void resume_collectors(uint64_t now);
 bool maintenance_blocking()const;void require_maintenance_idle(const std::string&record_id="")const;
 bool record_maintenance_busy(const std::string&id)const;
 void check_deadlines(uint64_t now);void notice(const std::string&code,const std::string&message);
};
}
