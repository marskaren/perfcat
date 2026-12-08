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
 Coordinator(fs::path data,fs::path adb,fs::path helper,Output output,fs::path reports_directory = {});
 ~Coordinator();
 void command(const json&command);
 void tick(uint64_t now=0);
 json snapshot()const;
 json hello()const;
 bool shutdown_requested()const{return shutdown_;}
 json export_snapshot()const;
 json archive_snapshot()const;
 void input_closed();
private:
 struct Input;
 Storage storage_;Adb adb_;fs::path helper_path_;Output output_;fs::path reports_directory_;
 std::string instance_=unique_id();uint64_t revision_=0,generation_=0,event_seq_=0;
 std::string selected_serial_;
 json target_observation_={{"transport","unknown"},{"process_alive",nullptr},{"source","none"},{"observed_host_ns","0"}};
 void observe_target(json evidence,uint64_t now,bool persist=true);void target_error(const std::string&code,uint64_t now);
 json pending_process_choices_=nullptr;
 json target_=nullptr,capabilities_=json::array(),session_=nullptr,metrics_=json::object(),diagnostics_=json::array(),probe_hello_;
 std::string lifecycle_="idle",persistence_="none",settlement_="none",integrity_="unknown",cleanup_="not_required";
 uint64_t baseline_grace_until_=0,start_request_=0,start_actual_=0,last_observation_=0,waiting_since_=0,stop_at_=0,probe_at_=0,last_push_=0,last_valid_until_=0,sequence_=0;
 uint64_t recovery_first_=0,recovery_seq_=0;std::string recovery_metric_;
 bool shutdown_=false,suspended_=false,stop_barrier_=false,first_committed_=false,draining_=false,rebinding_=false;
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
 };
 std::map<uint64_t,PendingClassification> pending_classifications_;
 void frame_classification(const json&revision,uint64_t received);
 uint64_t last_frame_ns_=0,frame_segment_=0,last_frame_host_ns_=0;
 json frame_capability_=nullptr;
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
 struct PreparingSource {std::set<std::string>metrics;std::unique_ptr<HelperRun>probe;std::shared_ptr<CollectionTask>task;json result=nullptr;std::string deployment;};
 std::map<std::string,PreparingSource>preparing_sources_;
 bool start_target_pending_=false;
 bool operation_active()const;
 json operation_snapshot(uint64_t now)const;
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
 struct Pending {json command;std::string kind;uint64_t generation;std::future<json>future;};std::vector<Pending>pending_;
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
 json rebind_target_=nullptr;uint64_t target_watch_at_=0,rebind_not_before_=0;
 bool target_watch_busy_=false;uint64_t target_watch_next_=0,target_watch_sequence_=0,target_watch_accepted_=0;unsigned target_watch_failures_=0;
 std::shared_ptr<CollectionTask> target_watch_task_;
 void enqueue(std::string owner,std::string kind,uint64_t generation,json data);
 bool persist_session(uint64_t now);void storage_failed(const std::exception&error,uint64_t now);
 void cleanup_result(const std::string&source,uint64_t generation,const std::string&result);
 std::map<std::string,std::string> cleanup_tasks_,cleanup_deployments_;
 struct CleanupRetry{std::string record,source,serial,deployment;uint64_t generation,next;std::string operation_instance;};
 std::vector<CleanupRetry>cleanup_retries_;bool cleanup_retry_busy_=false;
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
