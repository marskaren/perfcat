#include "perfcat/capture_plan.hpp"
#include "perfcat/component_contract.hpp"
#include "perfcat/analysis_thresholds.hpp"
#include "perfcat/scene_labels.hpp"
#include "perfcat/report_comparison.hpp"
#include "perfcat/report_dataset.hpp"
#ifdef PERFCAT_BUILD_EXPORT
#include "report_attachments.hpp"
#endif
#include <iostream>
#include "perfcat/coordinator.hpp"
#include "perfcat/helper.hpp"
#include "perfcat/frame_selection.hpp"
#include "perfcat/report_paths.hpp"
#include "perfcat/frametimeline.hpp"
#include "perfcat/protocol.hpp"
#include <algorithm>
#include <fstream>
#include <cmath>
#include "perfcat/observations.hpp"
namespace perfcat {
namespace {
json action(bool enable,const std::string&reason){return {{"enabled",enable},{"reason",enable?"":reason}};}
json job_projection(const json&jobs){json result=json::array();size_t terminal=0;for(auto i=jobs.rbegin();i!=jobs.rend();++i){auto status=i->value("status","");bool done=status=="succeeded"||status=="failed"||status=="cancelled"||status=="abandoned";if(done&&terminal++>=20)continue;json entry=json::object();for(auto key:{"id","status","kind","type","record_id","progress","source_reference","cleanup_pending"})if(i->contains(key))entry[key]=(*i)[key];entry["error"]=i->value("error","").substr(0,2000);result.push_back(entry);}return result;}
bool active(const std::string&l){return l=="starting"||l=="recording"||l=="stopping"||l=="saving";}
json caps_unavailable(const std::string&reason){json c=json::array();for(auto [id,name,unit]:std::vector<std::tuple<std::string,std::string,std::string>>{{"fps","显示FPS","FPS"},{"frame_interval","显示帧间隔","ms"},{"slow_frames","工具慢帧","次"},{"long_frames","客观长帧间隔（>100ms）","次"},{"tool_jank","Jank（帧间隔算法）","次"},{"tool_big_jank","BigJank（帧间隔算法）","次"},{"system_jank","系统Jank（需平台分类来源）","次"},{"app_cpu","App主进程CPU（单核等效）","%"},{"app_cpu_normalized","App主进程CPU（整机占比）","%"},{"system_cpu","整机CPU","%"},{"app_rss","App主进程RSS","MiB"},{"app_pss","App主进程PSS","MiB"},{"battery","电池电量、温度与充电状态",""},{"battery_current","整机电池净电流（放电为正）","mA"},{"battery_voltage","电池电压","V"},{"battery_power","整机电池侧净功率","mW"},{"battery_charge","整机电池侧累计电荷","mAh"},{"battery_energy","整机电池侧累计能耗","mWh"},{"thermal","热传感器与热限制等级",""},{"cpu_frequency","各CPU核心频率与在线状态",""},{"system_network","整机各接口收发流量（不合计）",""}})c.push_back({{"id",id},{"name",name},{"unit",unit},{"available",false},{"state","unknown"},{"reason",id=="system_jank"?"尚未验证目标游戏的 FrameTimeline 系统分类":reason},{"source",""},{"period_ms",1000}});return c;}
}
Coordinator::Coordinator(fs::path data,fs::path adb,fs::path helper,Output out,fs::path reports_directory,std::optional<uint16_t> smart_socket_port,std::string smart_socket_host,std::string unsupported_adb_endpoint):storage_(std::move(data)),adb_(std::move(adb),storage_.root()/"diagnostics"/"frames",smart_socket_port,std::move(smart_socket_host),std::move(unsupported_adb_endpoint)),helper_path_(std::move(helper)),output_(std::move(out)),reports_directory_(reports_directory.empty()?module_path().parent_path()/"reports":fs::absolute(reports_directory).lexically_normal()){capabilities_=caps_unavailable("请选择设备和应用后检查能力");
#ifdef PERFCAT_BUILD_EXPORT
exports_=std::make_unique<ExportJobs>(module_path().parent_path()/"perfcat-export-worker.exe",storage_.root()/"export-jobs");
archives_=std::make_unique<ArchiveJobs>(module_path().parent_path()/"perfcat-archive-worker.exe",storage_.root()/"archive-jobs",storage_.root()/"records");
#endif
storage_.interrupt_start_operations();for(const auto&task:storage_.pending_operation_cleanup())enqueue_cleanup_retry({task.value("record_id",std::string()).empty()?("operation/"+task.at("operation").get<std::string>()):task.value("record_id",std::string()),task.at("source"),task.at("serial"),task.at("deployment"),number(task,"generation"),host_now_ns(),task.at("instance"),task.value("expect_frametimeline",false),task.at("operation"),task.value("task_key",std::string()),task.value("boot_id",std::string()),task.value("hardware_serial",std::string())});maintenance_jobs_=storage_.maintenance_list();recovery_pending_=storage_.has_pending_recovery();
}
Coordinator::~Coordinator(){cancel_final_summary();if(start_task_)start_task_->cancelled=true;if(frame_task_)frame_task_->cancelled=true;for(auto&[group,source]:resources_)source.task->cancelled=true;if(probe_task_)probe_task_->cancelled=true;if(target_watch_task_)target_watch_task_->cancelled=true;for(auto&[group,source]:preparing_sources_)source.stop();for(auto&[id,cancel]:wireless_jobs_)*cancel=true;if(attachments_)attachments_->stop();attachments_.reset();for(auto&[group,source]:resources_)if(source.run)source.run->stop();if(probe_)probe_->stop();if(frames_)frames_->stop();resources_.clear();probe_.reset();frames_.reset();preparing_sources_.clear();pending_.clear();}
json Coordinator::snapshot()const{auto now=host_now_ns();bool available=false;for(auto&c:capabilities_)available|=c.value("available",false);json session=session_;project_attachment_manifest(session);if(!session.is_null()){session["startup"]=startup_status(now);session["elapsed_ms"]=start_actual_?(now-start_actual_)/1000000ULL:0;if(stop_barrier_&&session.contains("end_host_ns")&&!session["end_host_ns"].is_null()&&start_actual_)session["elapsed_ms"]=(number(session,"end_host_ns")-start_actual_)/1000000ULL;session["unobservable_remaining_ms"]=waiting_since_?json(now>=waiting_since_+300000000000ULL?0:(waiting_since_+300000000000ULL-now)/1000000ULL):json(nullptr);}
 bool start_enabled=!active(lifecycle_)&&!maintenance_blocking()&&!recovery_pending_&&!target_.is_null()&&!operation_active()&&!start_target_pending_&&preparing_sources_.empty();
 std::string start_reason=maintenance_blocking()?"正在进行记录维护，完成后可开始":recovery_pending_?"存在待处理的恢复记录，请先到本地记录处理":(operation_active()||start_target_pending_)?"上一次启动仍在进行":!preparing_sources_.empty()?"正在准备采集源":target_.is_null()?"请先选择在线设备与目标应用":"当前测试正在进行";
 return {{"core_instance_id",instance_},{"control_revision",dec(revision_)},{"event_sequence",dec(event_seq_)},{"target_generation",dec(generation_)},{"lifecycle",lifecycle_},{"persistence",persistence_},{"settlement",settlement_},{"integrity",integrity_},{"cleanup",cleanup_},{"device_state",now>number(target_observation_,"observed_host_ns")+15000000000ULL?"unknown":target_observation_.value("transport","unknown")},{"target_observation",target_observation_},{"target",target_},{"session",session},{"start_operation",operation_snapshot(now)},{"capabilities",capabilities_},{"frame_target",{{"mode",target_.is_object()&&!selected_frame_layer(target_).empty()?"manual":"automatic"},{"selected_layer",target_.is_object()?selected_frame_layer(target_):""},{"active_layer",frame_capability_.is_object()?frame_capability_.value("layer_name",""):""},{"candidates",frame_capability_.is_object()?frame_capability_.value("candidates",json::array()):json::array()},{"reason",frame_capability_.is_object()?frame_capability_.value("reason",""):""}}},{"metrics",metrics_},{"allowed_actions",{{"start",action(start_enabled,start_reason)},{"cancel_start",action(operation_active()||(active(lifecycle_)&&!stop_barrier_),"没有可取消的启动操作")},{"stop",action((lifecycle_=="starting"||lifecycle_=="recording")&&!stop_barrier_,"没有活动测试")}}},{"diagnostics",diagnostics_},{"export_jobs",export_snapshot()},{"archive_jobs",archive_snapshot()},{"maintenance_jobs",job_projection(maintenance_jobs_)},{"recovery_required",recovery_pending_},{"save_directory",utf8_path(storage_.save_directory())},{"metric_health",health_.snapshot()}};
}
json Coordinator::hello()const{return {{"type","hello"},{"component_contract",component_contract},{"protocol_version",1},{"core_instance_id",instance_},{"snapshot",snapshot()}};}
void Coordinator::notice(const std::string&code,const std::string&m){diagnostics_.push_back({{"code",code},{"message",m},{"host_time_ns",dec(host_now_ns())}});while(diagnostics_.size()>32)diagnostics_.erase(diagnostics_.begin());}
void Coordinator::emit(){event_seq_++;output_({{"type","event"},{"protocol_version",1},{"core_instance_id",instance_},{"session_id",session_.is_null()?json(nullptr):session_["id"]},{"control_revision",dec(revision_)},{"event_sequence",dec(event_seq_)},{"event_name","snapshot"},{"snapshot",snapshot()}});last_push_=host_now_ns();}
void Coordinator::response(const json&c,json result){if(result.is_object()&&result.contains("record"))project_attachment_manifest(result["record"]);json r={{"type","response"},{"protocol_version",1},{"core_instance_id",instance_},{"command_id",c.is_object()&&c.contains("command_id")&&c["command_id"].is_string()?c["command_id"].get<std::string>():""},{"ok",true},{"result",std::move(result)},{"snapshot",snapshot()}};auto name=c.value("name","");if(replies_.size()<4096&&name!="read_record"&&name!="list_history"&&name!="list_attachments"&&name!="heartbeat"&&name!="ping"&&name!="subscribe_snapshot"&&name!="compare_records"&&!name.starts_with("query_")&&name!="cancel_query"&&!name.starts_with("get_"))replies_[c.value("command_id","")]=r;output_(std::move(r));}
void Coordinator::failure(const json&c,const Error&e){json error={{"code",e.code},{"message",e.what()}};if(e.candidates.is_array())error["candidates"]=e.candidates;output_({{"type","response"},{"protocol_version",1},{"core_instance_id",instance_},{"command_id",c.is_object()&&c.contains("command_id")&&c["command_id"].is_string()?c["command_id"].get<std::string>():""},{"ok",false},{"error",error},{"snapshot",snapshot()}});}
static json frame_capabilities(const json&base,const json&frame){
 auto caps=base;for(auto&cap:caps){auto id=cap.at("id").get<std::string>();if(!frame_metric(id))continue;
 auto value=id=="system_jank"?frame.value("system_jank",json::object()):frame;bool available=value.value("available",false);
 cap["available"]=available;cap["source"]=value.value("source",std::string());cap["reason"]=value.value("reason","帧来源尚不可用");cap["period_ms"]=500;cap["support_level"]=available?"experimental":"unavailable";
 }return caps;
}
std::shared_ptr<CollectionTask> Coordinator::new_task(const std::string&source,uint64_t deadline)const{
 auto task=std::make_shared<CollectionTask>();
 task->deployment=shared_deployment_;
 task->clocks=shared_clocks_;
 task->source=source;
 task->deadline_ns=deadline;
 return task;
}
void Coordinator::clear_clock_cache(){
 shared_clocks_->epoch.fetch_add(1,std::memory_order_acq_rel);
 std::lock_guard lock(shared_clocks_->mutex);
 shared_clocks_->mappings.clear();
 shared_clocks_->key_epochs.clear();
}
uint64_t Coordinator::next_deadline_ns(uint64_t now)const{
 {std::lock_guard lock(queue_mutex_);if(!queue_.empty()||overflow_)return now;}
 for(const auto&p:pending_)if(p.future.wait_for(std::chrono::milliseconds(0))==std::future_status::ready)return now;
 if(!final_summary_record_.is_null()&&pending_.size()<4&&lifecycle_=="ended"&&!operation_active()&&!session_.is_null()&&session_.value("id","")==final_summary_record_.value("id","")&&!shutdown_)return now;
 uint64_t next=now+50000000ULL;
 auto cap=[&](uint64_t at){if(at&&at<next)next=at;};
 if(operation_active())cap(number(start_operation_,"deadline_host_ns"));
 const bool op_started=start_operation_.is_object()&&start_operation_.value("status","")=="started";
 bool has_unhandled_prep_deadline=false;
 if(operation_active()||op_started){
  for(const auto&[g,src]:preparing_sources_)if(!src.deadline_handled){has_unhandled_prep_deadline=true;break;}
  if(!has_unhandled_prep_deadline&&!promoted_checking_deadline_handled_&&op_started){
   for(const auto&id:start_operation_.value("requested_metrics",json::array())){
    for(const auto&cap_item:capabilities_)if(cap_item.at("id")==id&&cap_item.value("state","")=="checking"){has_unhandled_prep_deadline=true;break;}
    if(has_unhandled_prep_deadline)break;
   }
  }
 }
 if(has_unhandled_prep_deadline&&start_operation_.is_object())cap(number(start_operation_,"deadline_host_ns"));
 if(pending_system_jank()&&start_operation_.is_object())cap(number(start_operation_,"deadline_host_ns"));
 if(active(lifecycle_)&&!stop_barrier_){
  if(lifecycle_=="starting"&&baseline_grace_until_&&startup_ready())cap(baseline_grace_until_);
  if(lifecycle_=="starting"&&start_request_)cap(start_request_+15000000000ULL);
  if(lifecycle_=="recording"&&start_actual_)cap(start_actual_+28800000000000ULL);
  if(waiting_since_)cap(waiting_since_+300000000000ULL);
  if(lifecycle_=="recording"&&!waiting_since_&&last_valid_until_)cap(last_valid_until_);
 }
 if(probe_&&probe_at_&&!probe_timeout_sent_)cap(probe_at_+15000000000ULL);
 if(stop_barrier_&&!resources_.empty()&&stop_at_&&!cleanup_timeout_sent_)cap(stop_at_+20000000000ULL);
 if(rebinding_&&!rebind_target_.is_null()&&!stop_barrier_&&!suspended_&&resources_.empty()&&!frames_&&rebind_not_before_)cap(rebind_not_before_);
 if(!cleanup_retry_busy_&&!suspended_&&pending_.size()<4&&!maintenance_busy_)for(const auto&t:cleanup_retries_)cap(t.next);
 if((active(lifecycle_)||operation_active())&&last_push_)cap(last_push_+200000000ULL);
 return next;
}
void Coordinator::require_revision(const json&c){if(number(c,"expected_control_revision")!=revision_||number(c,"target_generation")!=generation_)throw Error("stale_state","准备条件已变化，已同步最新状态，请重新操作");}
void Coordinator::async(const json&c,std::string kind,std::function<json()>work){
 if(pending_.size()>=4)throw Error("busy","设备检查正在进行，请稍后重试");
 auto promise=std::make_shared<std::promise<json>>();
 auto future=promise->get_future();
 auto wake=wake_;
 auto worker=std::async(std::launch::async,[promise=std::move(promise),wake=std::move(wake),work=std::move(work)]()mutable{
  try{promise->set_value(work());}
  catch(...){promise->set_exception(std::current_exception());}
  wake->notify();
 });
 pending_.push_back({c,std::move(kind),generation_,std::move(future),std::move(worker),suspend_epoch_});
}
void Coordinator::enqueue(std::string owner,std::string kind,uint64_t generation,json data){{std::lock_guard lock(queue_mutex_);if(queue_.size()>=256){overflow_=true;}else queue_.push_back({std::move(owner),std::move(kind),generation,std::move(data),host_now_ns()});}wake_->notify();}
void Coordinator::command(const json&c){try{validate_command(c);if(c.at("core_instance_id")!=instance_)throw Error("core_instance_changed","采集核心已重启；旧测试只恢复已提交记录，不自动继续");auto cid=c.at("command_id").get<std::string>();if(replies_.contains(cid)){auto r=replies_.at(cid);if(c.value("name","")=="start"&&start_operation_.is_object()&&c.value("start_operation_id","")==start_operation_.value("start_operation_id",""))r["result"]=operation_snapshot(host_now_ns());r["snapshot"]=snapshot();output_(r);return;}auto name=c.at("name").get<std::string>();const auto&p=c.at("payload");auto now=host_now_ns();check_deadlines(now);if((operation_active()||start_target_pending_||!preparing_sources_.empty())&&(name=="select_target"||name=="select_window"||name=="probe"||name=="shutdown"||name=="set_save_directory"))throw Error("busy","启动准备或取消清理尚未完成");
 if(name=="select_target"||name=="select_window")cancel_final_summary();
 if(name=="heartbeat"||name=="ping"){response(c,{{"host_time_ns",dec(now)}});return;}
 if(name=="subscribe_snapshot"){response(c,{{"snapshot",snapshot()},{"event_sequence",dec(event_seq_)}});return;}
 #include "coordinator_wireless.inc"
 if(name=="list_devices"){async(c,name,[adb=adb_]{return adb.logical_devices();});return;}
 if(name=="list_apps"){auto serial=p.at("serial").get<std::string>();async(c,name,[adb=adb_,serial,include=p.value("include_system",false)]{return adb.apps(serial,include);});return;}
 if(name=="select_target"){require_revision(c);if(active(lifecycle_)||probe_command_||!wireless_jobs_.empty())throw Error("busy","测试、能力检查或无线操作期间不能更换目标");auto serial=p.at("serial").get<std::string>(),package=p.at("package").get<std::string>();auto previous_target=target_;auto pid=p.value("pid","");json expected_candidate=nullptr;
  if(pending_process_choices_.is_object()&&pending_process_choices_["serial"]==serial&&pending_process_choices_["package"]==package){
   for(const auto& candidate:pending_process_choices_["candidates"])if(candidate["pid"]==pid)expected_candidate=candidate;
  }else pending_process_choices_=nullptr;
  if(!target_.is_null())select_target_candidates_=capabilities_;
  selected_serial_=serial;generation_++;revision_++;target_=nullptr;frame_capability_=nullptr;capabilities_=caps_unavailable("正在核实目标身份");async(c,name,[adb=adb_,serial,package,previous_target,pid,expected_candidate,helper=helper_path_]{auto result=preserve_frame_selection(previous_target,adb.target(serial,package,true,pid,expected_candidate));if(!helper.empty()){try{result["helper_sha256"]=adb.component_hash(helper);}catch(...){}}return result;});emit();return;}
 if(name=="select_window"){
  require_revision(c);if(active(lifecycle_)||probe_command_||target_.is_null())throw Error("busy","请在测试结束且能力检查完成后选择窗口");
  const auto layer_name=p.at("layer_name").get<std::string>();
  if(!layer_name.empty()){
   bool eligible=false;std::string layer_id;
   if(frame_capability_.is_object())for(const auto&candidate:frame_capability_.value("candidates",json::array()))if(candidate.value("layer_name","")==layer_name&&candidate.value("eligible",false)){eligible=true;layer_id=candidate.value("layer_id","");}
   if(!eligible)throw Error("window_not_verified","所选窗口未通过归属与可见性验证，请重新检查能力");
   target_["frame_selection"]=bind_frame_selection(target_,layer_name,layer_id);
  }else target_.erase("frame_selection");
  generation_++;revision_++;probe_at_=0;
  for(auto&cap:capabilities_)if(frame_metric(cap.at("id").get<std::string>())){
   cap["available"]=false;cap["state"]="unknown";cap["reason"]="窗口选择已变化，请重新检查帧能力";cap.erase("identity");cap.erase("checked_host_ns");
  }
  select_target_candidates_.erase(std::remove_if(select_target_candidates_.begin(),select_target_candidates_.end(),[](const json&v){return frame_metric(v.value("id",""));}),select_target_candidates_.end());
  frame_capability_=nullptr;response(c,{{"target",target_}});emit();return;
 }
 if(name=="probe"){require_revision(c);if(active(lifecycle_)||probe_command_||!wireless_jobs_.empty()||target_.is_null())throw Error("not_ready","请先选择可运行应用，等待当前操作结束");probe_command_=c;probe_at_=now;probe_timeout_sent_=false;probe_task_=new_task("diagnostic",now+15000000000ULL);probe_helper_done_=false;probe_frame_done_=false;frame_capability_=nullptr;async(c,"frame_probe",[adb=adb_.scoped(probe_task_),helper=helper_path_,target=target_,g=generation_]{return probe_frames(adb,helper,target,g);});auto sid="probe_"+unique_id();probe_=std::make_unique<HelperRun>(adb_.scoped(probe_task_),helper_path_,target_,sid,std::vector<std::string>{"app_cpu","system_cpu","app_rss","battery","cpu_frequency","system_network","app_pss","battery_power","battery_charge","battery_energy","thermal"},[this,sid,g=generation_](std::string k,json d){enqueue(sid,std::move(k),g,std::move(d));},true);return;}
 if(name=="start"){start(c);return;}
 if(name=="cancel_start"){auto operation=c.at("start_operation_id").get<std::string>();if(operation_active()&&operation==start_operation_.value("start_operation_id","")){fail_start("cancelled","用户取消开始",now);response(c,operation_snapshot(now));return;}auto prior=storage_.operation(instance_,operation);if(!prior){storage_.save_operation(instance_,operation,{{"cancelled",true},{"session_id",nullptr}});response(c,{{"cancelled",true},{"session_id",nullptr}});return;}if(!session_.is_null()&&session_.value("start_operation_id","")==operation&&active(lifecycle_))stop(first_committed_?"user_stop":"user_cancel_start",now);response(c,storage_.operation(instance_,operation).value_or(*prior));return;}
 if(name=="stop"){if(operation_active()){fail_start("cancelled","用户取消开始",now);response(c,operation_snapshot(now));return;}if(session_.is_null()||c.at("session_id")!=session_["id"])throw Error("session_mismatch","此结束命令不属于当前测试");stop("user_stop",now);response(c,{{"session_id",session_["id"]},{"lifecycle",lifecycle_}});return;}
 #include "coordinator_conditions_commands.inc"
 #include "coordinator_workspace.inc"
 #include "coordinator_attachments.inc"
 #include "coordinator_maintenance_commands.inc"
 if(name=="set_save_directory"){if(maintenance_blocking())throw Error("maintenance_busy","维护期间请稍后修改保存目录");if(p.value("reset_default",false))storage_.reset_save_directory();else storage_.set_save_directory(from_utf8(p.at("path")));response(c,{{"save_directory",utf8_path(storage_.save_directory())},{"metric_health",health_.snapshot()}});emit();return;}
 if(name=="get_storage_status"){auto path=storage_.save_directory();async(c,name,[path]{auto space=fs::space(path);return json{{"available_bytes",dec(space.available)},{"capacity_bytes",dec(space.capacity)}};});return;}
 if(name=="list_history"){response(c,storage_.history(p.value("offset",0U),p.value("limit",50U),p.value("query",""),p.value("filters",json::object())));return;}
 if(name=="read_record"){if(record_maintenance_busy(p.at("record_id")))throw Error("maintenance_busy","记录维护进行中，请稍后读取");std::optional<std::pair<double,double>>range;if(p.contains("interval"))range={{p["interval"].at("from_ms").get<double>(),p["interval"].at("to_ms").get<double>()}};async(c,"read_record",[this,p,range]{return storage_.read(p.at("record_id").get<std::string>(),p.value("offset",0U),p.value("limit",1000U),range);});return;}
 if(name=="compare_records"){
  if(record_maintenance_busy(p.at("record_a"))||record_maintenance_busy(p.at("record_b")))throw Error("maintenance_busy","所选记录正在维护，请稍后对比");
  async(c,"compare_records",[this,p]{
   auto range=[&](const char*key)->std::optional<std::pair<double,double>>{if(!p.contains(key)||p[key].is_null())return std::nullopt;return {{p[key].at("from_ms").get<double>(),p[key].at("to_ms").get<double>()}};};
   auto a=storage_.read(p.at("record_a"),0,0,range("interval_a")),b=storage_.read(p.at("record_b"),0,0,range("interval_b"));
   return compare_records(a,b,p.value("options",json::object()));
  });return;
 }
 #ifdef PERFCAT_BUILD_EXPORT
 if(name=="export_comparison"){
  if(maintenance_blocking())throw Error("maintenance_busy","记录维护进行中，请稍后导出");
  auto a=storage_.record(p.at("record_a")),r=storage_.record(p.at("record_b"));
  if(r.value("lifecycle","")!="ended"||a.value("lifecycle","")!="ended")throw Error("record_unsealed","请先结束并保存两条记录");
  a["_report_interval"]=p.value("interval_a",json(nullptr));r["_report_interval"]=p.value("interval_b",json(nullptr));
  if(p.contains("selection_a"))a["_report_selection"]=p["selection_a"];if(p.contains("selection_b"))r["_report_selection"]=p["selection_b"];
  a["_report_selected_only"]=r["_report_selected_only"]=p.value("selected_only",false);
  r["_comparison"]={{"a_record",a},{"options",p.value("options",json::object())}};r["_comparison_database"]=utf8_path(storage_.record_path(a)/"session.sqlite");r["source_record_ids"]=json::array({a["id"],r["id"]});
  freeze_report_attachments(r,p);auto job=exports_->submit(r,storage_.record_path(r)/"session.sqlite",report_output_path(reports_directory_,p,"output_dir"),c.at("command_id"),p.value("output_dir","").empty()?"reports":"");response(c,{{"job_id",job.at("job_id")},{"job",exports_->get(job.at("job_id"))}});emit();return;
 }
 if(name=="export_report"){
  if(maintenance_blocking())throw Error("maintenance_busy","记录维护进行中，请稍后导出");
  auto id=p.at("record_id").get<std::string>();
  auto r=storage_.record(id);if(r.value("lifecycle","")!="ended"||r.value("sealed_data_revision","0")=="0")throw Error("record_unsealed","请先结束并保存这条记录");r["_report_interval"]=p.value("interval",json(nullptr));
  if(p.contains("selection"))r["_report_selection"]=p["selection"];r["_report_selected_only"]=p.value("selected_only",false);
  freeze_report_attachments(r,p);auto job=exports_->submit(r,storage_.record_path(r)/"session.sqlite",report_output_path(reports_directory_,p,"output_dir"),c.at("command_id"),p.value("output_dir","").empty()?"reports":"");response(c,{{"job_id",job.at("job_id")},{"job",exports_->get(job.at("job_id"))}});emit();return;
 }
 if(name=="get_export"){response(c,exports_->get(p.at("job_id")));return;}
 if(name=="cancel_export"){response(c,exports_->cancel(p.at("job_id")));emit();return;}
 if(name=="retry_export"){response(c,exports_->retry(p.at("job_id")));emit();return;}
#else
 if(name=="export_report"||name=="get_export"||name=="cancel_export"||name=="retry_export")throw Error("export_not_ready","此构建未包含报告worker");
#endif
 if(name=="host_suspend"){suspended_=true;++suspend_epoch_;target_identity_verified_=false;select_target_candidates_=json::array();if(target_watch_task_)target_watch_task_->cancelled=true;if(start_task_)start_task_->cancelled=true;if(probe_task_)probe_task_->cancelled=true;if(operation_active())fail_start("failed","电脑休眠中断了本次启动，请恢复后重试",now);for(auto&[group,source]:resources_){if(source.task)source.task->cancelled=true;if(source.run)source.run->stop();}if(frame_task_)frame_task_->cancelled=true;if(frames_)frames_->stop();clear_clock_cache();if(lifecycle_=="recording"&&!waiting_since_)waiting_since_=now;notice("host_suspend","电脑即将休眠，采集缺口将保留");response(c,{});emit();return;}
 if(name=="host_resume"){suspended_=false;clear_clock_cache();wake_->notify();check_deadlines(now);notice("host_resume","电脑已恢复，正在核实采集状态");response(c,{});emit();return;}
 if(name=="shutdown"){
 cancel_final_summary();
#ifdef PERFCAT_BUILD_EXPORT
if((exports_&&exports_->busy())||(archives_&&archives_->busy()))throw Error("background_jobs","请先等待或取消后台导出/导入任务");
#endif
if(maintenance_blocking()||!pending_.empty())throw Error("maintenance_busy","后台读取或维护尚未完成，请等待");if(active(lifecycle_)||!resources_.empty()||frames_)throw Error("active_session","请先结束并保存测试");shutdown_=true;wake_->notify();response(c,{{"accepted",true}});return;}
 throw Error("unknown_command","该功能尚未实现或组件版本不匹配");
 }catch(const Error&e){failure(c,e);}catch(const std::exception&e){failure(c,Error("invalid_request",e.what()));}}
#include "coordinator_start_operation.inc"
#include "coordinator_session_start.inc"
#include "coordinator_conditions.inc"
#include "coordinator_observations.inc"
#include "coordinator_lifecycle.inc"
void Coordinator::check_deadlines(uint64_t now){if(!active(lifecycle_)||stop_barrier_)return;
 if(lifecycle_=="starting"&&baseline_grace_until_&&now>=baseline_grace_until_){
  begin_measurement(baseline_grace_until_,true);
  if(first_committed_){session_["integrity"]=integrity_;if(!persist_session(now))return;emit();}
 }
 if(start_actual_&&now>=start_actual_+28800000000000ULL){stop("duration_limit",now);return;}if(waiting_since_&&now>=waiting_since_+300000000000ULL){stop("unobservable_timeout",now);return;}if(lifecycle_=="starting"&&now>=start_request_+15000000000ULL){stop("startup_timeout",now);return;}if(lifecycle_=="recording"&&!waiting_since_&&last_valid_until_&&now>=last_valid_until_){waiting_since_=last_valid_until_;recovery_first_=0;if(integrity_!="with_gaps"){integrity_="with_gaps";session_["integrity"]=integrity_;if(!persist_session(now))return;}notice("all_unobservable","全部已选指标暂不可测，等待5分钟恢复");}}
void Coordinator::probe_result(const json&raw){capabilities_=caps_unavailable("当前组合尚无已验证的帧或PSS采集后端");auto&fields=raw.at("fields");auto valid=[&](const std::string&tag){return fields.contains(tag)&&fields[tag].value("status",1)==0;};for(auto&cap:capabilities_){auto id=cap["id"].get<std::string>();bool yes=id=="system_cpu"?valid("2")&&valid("4"):id=="app_cpu"?valid("1"):id=="app_cpu_normalized"?valid("1")&&valid("2")&&valid("4"):id=="app_rss"?valid("3"):id=="battery"?valid("6")||valid("7")||valid("8"):id=="cpu_frequency"?frequency_available(fields):id=="system_network"?valid("10"):id=="app_pss"?valid("11"):false;if(yes){cap["available"]=true;cap["reason"]="";cap["source"]=id=="app_rss"?"proc_status_rss_v1":id=="app_pss"?(fields.contains("13")&&number(fields["13"],"value")==1?"dumpsys_meminfo_pss_v1":"proc_smaps_rollup_v1"):id=="battery"?"battery_sysfs_v1":id=="cpu_frequency"?"cpufreq_sysfs_v1":id=="system_network"?"proc_net_dev_per_interface_v1":"proc_ticks_v1";cap["period_ms"]=(id=="battery"||id=="app_pss")?5000:1000;}}
 auto power=normalize_power(valid("14")?fields.at("14").value("observation",json::object()):json::object());
 for(auto&cap:capabilities_){auto id=cap.at("id").get<std::string>();if(power_metric(id)){bool available=power_source_available(power,id);cap["available"]=available;cap["source"]="battery_device_v1";cap["reason"]=available?"整机电池侧；外部供电时排除累计耗电":power.value("reason","来源不可用");
   if(!available&&!power.contains("api_contract"))cap["reason_code"]="battery_helper_missing"; else cap.erase("reason_code");
   if(!available&&id=="battery_charge"&&power.value("charge_uah",json(nullptr)).is_string()&&!power.value("charge_counter_qualified",false))
    cap["reason"]="剩余电荷来源未通过累计资格检查，且缺少可用的积分条件";auto&deps=cap["dependencies"]=json::array({"supply_state","device_clock"});auto mask=helper::power_fields(id);for(auto [bit,label]:{std::pair{helper::current,"current"}, {helper::voltage,"voltage"},{helper::charge,"remaining_charge"},{helper::energy,"remaining_energy"}})if(mask&bit)deps.push_back(label);}
  if(id=="thermal"){cap["available"]=valid("15")&&!normalize_thermal(fields.at("15").value("observation",json::object())).empty();cap["source"]="thermalservice_current_HAL_v2";cap["period_ms"]=5000;cap["reason"]=cap["available"]==true?"传感器由系统标注，可能包含虚拟温控值":"没有可读的当前 HAL 温度或系统热状态";}
  if(auto tag=battery_context_tag(fields);id=="battery"&&std::string_view(tag)!="6"&&valid(tag)){auto battery_context=std::string_view(tag)=="14"?power:normalize_power(fields.at(tag).value("observation",json::object()));cap["period_ms"]=5000;cap["available"]=battery_context["temperature_c"].is_number()||battery_context["level"].is_number();cap["source"]="battery_sources_v2";cap["reason"]=cap["available"]==true?"":battery_context.value("reason","");}
 }probe_at_=host_now_ns();revision_++;}
#include "coordinator_export.inc"
#include "coordinator_maintenance.inc"
#include "coordinator_health.inc"
#include "coordinator_sample.inc"
#include "coordinator_startup.inc"
#include "coordinator_frames.inc"
#include "coordinator_source_events.inc"
void Coordinator::tick(uint64_t now){if(!now)now=host_now_ns();if(attachments_&&stop_barrier_&&attachments_->finished()&&resources_.empty()&&!frames_)finish();
if(!maintenance_busy_&&pending_.empty()&&!active(lifecycle_)&&!probe_command_&&!operation_active()&&preparing_sources_.empty()){
 for(auto&job:maintenance_jobs_)if(job.value("status","")=="queued_recovery"){
  auto id=job.at("id").get<std::string>();maintenance_busy_=true;async(json::object(),"maintenance",[this,id]{return storage_.run_maintenance(id);});break;
 }
}
#ifdef PERFCAT_BUILD_EXPORT
if(exports_&&archives_&&now-export_tick_at_>=200000000ULL){
 export_tick_at_=now;
 uint64_t oldest=0;{std::lock_guard lock(queue_mutex_);if(!queue_.empty())oldest=queue_.front().received_ns;}
 auto lag=oldest&&now>=oldest?now-oldest:0;uint64_t free_bytes=UINT64_MAX;try{free_bytes=fs::space(storage_.save_directory()).available;}catch(...){}
 if(lag>1000000000ULL||free_bytes<1024ULL*1024*1024)export_pressure_=true;else if(lag<500000000ULL&&free_bytes>=2ULL*1024*1024*1024)export_pressure_=false;
 exports_->set_resource_pressure(export_pressure_,free_bytes<1024ULL*1024*1024?"本地可用空间低于1GiB，报告worker等待空间恢复":"采集待落盘队列超过1秒，报告worker让步");
 if(lag>2000000000ULL&&!pressure_violation_){pressure_violation_=true;notice("persistence_latency_budget_exceeded","待落盘数据延迟超过2秒，本次资源预算失败；不暂停采集，后台报告已让步");if(!session_.is_null()){session_["resource_budget_status"]="failed";session_["maximum_observed_queue_delay_ns"]=dec(lag);}}
 if(lag<500000000ULL)pressure_violation_=false;
 exports_->tick(!archives_->running()&&!maintenance_busy_&&!export_preparing_);
 archives_->tick(!exports_->running()&&!maintenance_busy_&&!export_preparing_);
 if(!export_preparing_&&!archives_->running()&&!maintenance_busy_&&pending_.size()<4){auto preparation=exports_->preparation_jobs();if(!preparation.empty()){auto job=preparation.front();try{auto frozen=exports_->preparation_input(job.at("id"));async(job,"export_preparation",[this,frozen,cancel=from_utf8(job.at("preparation_cancel_path"))]{return prepare_export_record(storage_,frozen,cancel);});export_preparing_=true;}catch(const std::exception&e){exports_->fail_preparation(job.at("id"),number(job,"preparation_generation"),e.what());notice("export_preparation_failed",e.what());emit();}}}
 for(auto&job:archives_->snapshot())if(job.value("status","")=="published_pending_catalog"&&!maintenance_busy_&&pending_.size()<4){
  maintenance_busy_=true;async(json{{"job_id",job.at("id")}},"import_register",[this,job]{auto r=storage_.register_import(job.at("id"),job.at("record"),from_utf8(job.at("published_dir").get<std::string>()));return json{{"record",r}};});
 }
 auto jobs=exports_->snapshot(),archive_jobs=archives_->snapshot();
 if(jobs!=last_export_snapshot_||archive_jobs!=last_archive_snapshot_){last_export_snapshot_=jobs;last_archive_snapshot_=archive_jobs;emit();}
}
#endif
if(baseline_grace_until_)check_deadlines(now);
prepare_start_tick(now);poll_health(now);check_deadlines(now);for(size_t i=0;i<pending_.size();){if(pending_[i].future.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready){i++;continue;}auto p=std::move(pending_[i]);pending_.erase(pending_.begin()+i);if(p.kind=="target_watch"){target_watch_busy_=false;target_watch_task_.reset();}if(p.kind=="wireless")wireless_jobs_.erase(p.command["payload"].value("operation_id",""));try{auto r=p.future.get();if(p.kind=="cleanup_retry"){accept_cleanup(r,now);}else if(p.kind=="select_target"){if(p.generation!=generation_||p.suspend_epoch!=suspend_epoch_)throw Error("stale_target","设备休眠或目标选择已变化，请重新选择目标");pending_process_choices_=nullptr;target_=r;target_identity_verified_=true;observe_target({{"transport","connected"},{"device_valid",true},{"process_alive",true},{"source","adb_target"}},now,false);revision_++;capabilities_=caps_unavailable("请检查当前目标可采集能力");if(select_target_candidates_.is_array()&&!select_target_candidates_.empty()){for(auto&cap:capabilities_){const auto id=cap.at("id").get<std::string>();auto prev=std::find_if(select_target_candidates_.begin(),select_target_candidates_.end(),[&](const json&v){return v.value("id","")==id;});if(prev!=select_target_candidates_.end()&&capability_cache_evidence(&*prev,capability_identity(target_,id),now).value("hit",false))cap=*prev;}select_target_candidates_=json::array();}response(p.command,{{"target",target_}});emit();}else if(p.kind=="start_target"){
 start_target_pending_=false;if(!operation_active()||p.generation!=generation_||p.command.value("start_operation_id","")!=start_operation_.value("start_operation_id",""))continue;
 target_=preserve_frame_selection(target_,r);target_identity_verified_=true;prepare_start_sources();
}else if(p.kind=="start_frame_probe"){
 if(p.generation==generation_&&start_operation_.is_object()&&p.command.value("start_operation_id","")==start_operation_.value("start_operation_id","")){
  frame_capability_=r;prepare_cleanup("frame",r.value("cleanup","unconfirmed"));
  if(r.contains("error_code")){auto code=r.value("error_code","");start_operation_["sources"]["frame"]["error_code"]=code;start_operation_["sources"]["frame"]["reason"]=r.value("reason","");if(global_source_failure(code))fail_start("failed",r.value("reason","采集组件不兼容"),now);}
  source_prepared("frame",frame_capabilities(capabilities_,r));preparing_sources_.erase("frame");advance_start();persist_operation();emit();
 }
}else if(p.kind=="start_recheck"){if(stop_barrier_||lifecycle_!="starting"||session_.value("start_operation_id","")!=p.command.value("start_operation_id","")||p.generation!=generation_)continue;if(r["boot_id"]!=target_["boot_id"]||r["version_code"]!=target_["version_code"]||r["package"]!=target_["package"])throw Error("target_changed","目标身份已变化，请重新检查能力");target_=preserve_frame_selection(target_,r);const uint64_t obs_ns=number(target_,"observed_host_ns",now);target_watch_at_=(obs_ns>0&&obs_ns<=now)?obs_ns:now;target_watch_full_at_=target_watch_at_;target_watch_next_=target_watch_at_+5000000000ULL;session_["target"]=target_;session_["startup_phase"]="baselines";launch_collectors();}else if(p.kind=="target_watch"){
 if(p.generation==generation_&&r.value("watch_session","")==session_.value("id","")&&number(r,"watch_sequence")>target_watch_accepted_){target_watch_accepted_=number(r,"watch_sequence");target_watch_failures_=0;target_watch_next_=now+5000000000ULL;if(r.value("watch_cost",json::object()).value("watch_mode","full_package_v1")=="full_package_v1")target_watch_full_at_=now;inspect_target(r,now);}
}else if(p.kind=="frame_probe"){frame_capability_=r;probe_frame_done_=true;finish_probe();}
#ifdef PERFCAT_BUILD_EXPORT
else if(p.kind=="import_register"){maintenance_busy_=false;archives_->acknowledge_import(p.command.at("job_id"));emit();}else if(p.kind=="export_preparation"){export_preparing_=false;exports_->complete_preparation(p.command.at("id"),number(p.command,"preparation_generation"),r);emit();}
#endif
else if(p.kind=="final_summary"){accept_final_summary(p.command.at("record"),r,p.generation);}
else if(p.kind=="maintenance"){maintenance_busy_=false;maintenance_jobs_=storage_.maintenance_list();recovery_pending_=storage_.has_pending_recovery();emit();}else if(p.kind=="reanalyze_record"){maintenance_busy_=false;response(p.command,r);emit();}else if(p.kind=="list_devices"){
  if(!selected_serial_.empty()){std::string state="disconnected";for(auto&d:r["devices"])if(d["serial"]==selected_serial_)state=d["state"]=="device"?"connected":d["state"].get<std::string>();observe_target({{"transport",state},{"device_valid",state=="connected"?json(true):json(nullptr)},{"source","adb_devices"}},now,false);}
  response(p.command,r);
 }else response(p.command,r);}catch(const Error&e){
if(p.kind=="final_summary"){if(e.code!="query_cancelled"&&p.generation==generation_&&lifecycle_=="ended"&&p.command.at("record").value("id","")==session_.value("id","")){notice("final_summary_failed",e.what());emit();}continue;}
#ifdef PERFCAT_BUILD_EXPORT
if(p.kind=="export_preparation"){export_preparing_=false;exports_->fail_preparation(p.command.at("id"),number(p.command,"preparation_generation"),e.what());emit();continue;}
#endif
if(p.kind=="start_target"){start_target_pending_=false;if(p.generation==generation_)fail_start("failed",e.what(),now);}else if(p.kind=="start_frame_probe"){if(p.generation==generation_){start_operation_["sources"]["frame"]["error_code"]="probe_failed";prepare_cleanup("frame","unconfirmed");source_prepared("frame",frame_capabilities(capabilities_,{{"available",false},{"reason",e.what()}}));preparing_sources_.erase("frame");advance_start();persist_operation();}}else if(p.kind=="start_recheck"){notice(e.code,e.what());stop("startup_failed",now);}else if(p.kind=="frame_probe"){frame_capability_={{"available",false},{"reason",e.what()}};probe_frame_done_=true;finish_probe();}else if(p.kind=="target_watch"){if(p.generation==generation_&&p.command.value("watch_session","")==session_.value("id","")&&lifecycle_=="recording"&&!stop_barrier_){target_watch_failures_=std::min(4U,target_watch_failures_+1);target_watch_next_=now+std::min(30ULL,5ULL<<(target_watch_failures_-1))*1000000000ULL;target_error(e.code,now);notice(e.code,e.what());}}else{if(p.kind=="select_target"&&p.generation==generation_){
  if(e.code=="ambiguous_process"&&e.candidates.is_array()){pending_process_choices_=p.command.at("payload");pending_process_choices_["candidates"]=e.candidates;}
  capabilities_=caps_unavailable(e.what());
  target_error(e.code,now);
  emit();
 }if(p.kind=="reanalyze_record"||p.kind=="maintenance"||p.kind=="import_register")maintenance_busy_=false;if(p.kind=="import_register")notice("import_catalog_failed",e.what());else failure(p.command,e);}}catch(const std::exception&e){
if(p.kind=="final_summary"){if(p.generation==generation_&&lifecycle_=="ended"&&p.command.at("record").value("id","")==session_.value("id","")){notice("final_summary_failed",e.what());emit();}continue;}
#ifdef PERFCAT_BUILD_EXPORT
if(p.kind=="export_preparation"){export_preparing_=false;exports_->fail_preparation(p.command.at("id"),number(p.command,"preparation_generation"),e.what());emit();continue;}
#endif
if(p.kind=="start_target"){start_target_pending_=false;if(p.generation==generation_)fail_start("failed",e.what(),now);}else if(p.kind=="start_frame_probe"){if(p.generation==generation_){start_operation_["sources"]["frame"]["error_code"]="probe_failed";prepare_cleanup("frame","unconfirmed");source_prepared("frame",frame_capabilities(capabilities_,{{"available",false},{"reason",e.what()}}));preparing_sources_.erase("frame");advance_start();persist_operation();}}else if(p.kind=="start_recheck"){notice("start_failed",e.what());stop("startup_failed",now);}else if(p.kind=="frame_probe"){frame_capability_={{"available",false},{"reason",e.what()}};probe_frame_done_=true;finish_probe();}else if(p.kind=="target_watch"){if(p.generation==generation_&&p.command.value("watch_session","")==session_.value("id","")&&lifecycle_=="recording"&&!stop_barrier_){target_watch_next_=now+30000000000ULL;target_error("unknown",now);notice("target_unavailable",e.what());}}else{if(p.kind=="select_target"&&p.generation==generation_){capabilities_=caps_unavailable(e.what());target_error("device_query",now);emit();}if(p.kind=="reanalyze_record"||p.kind=="maintenance"||p.kind=="import_register")maintenance_busy_=false;if(p.kind=="import_register")notice("import_catalog_failed",e.what());else failure(p.command,Error("device_query",e.what()));}}}
 std::deque<Input>events;bool overflow=false;{std::lock_guard lock(queue_mutex_);events.swap(queue_);overflow=overflow_;overflow_=false;}if(overflow){notice("capture_queue_overflow","采集队列超限，已停止并记录缺失");integrity_="with_gaps";stop("queue_overflow",now);}for(auto&e:events)helper_event(e,now);if(probe_&&!probe_timeout_sent_&&now>probe_at_+15000000000ULL){probe_timeout_sent_=true;probe_->stop();}if(stop_barrier_&&!cleanup_timeout_sent_&&!resources_.empty()&&now>stop_at_+20000000000ULL){cleanup_timeout_sent_=true;for(auto&[name,source]:resources_)if(source.run)source.run->stop();notice("cleanup_timeout","设备清理尚未确认，本地正在完成保存");}
 refresh_final_summary();retry_cleanup(now);resume_collectors(now);if(lifecycle_=="recording"&&!stop_barrier_&&!suspended_&&!rebinding_&&!target_watch_busy_&&now>=target_watch_next_&&now-target_watch_at_>=5000000000ULL&&pending_.size()<4){
 target_watch_at_=now;auto old=target_;const bool need_full_watch=!old.value("process_alive",false)||old.value("version_code","").empty()||!target_watch_full_at_||now<target_watch_full_at_||(now-target_watch_full_at_>=30000000000ULL);auto task=start_task_?start_task_->child("target_watch",now+5000000000ULL):new_task("target_watch",now+5000000000ULL);auto sequence=++target_watch_sequence_;
 auto watch_session=session_.at("id").get<std::string>();async(json{{"watch_session",watch_session}},"target_watch",[adb=adb_.scoped(task),old,sequence,watch_session,need_full_watch]{json result;auto run_full=[&]{try{return adb.watch_target(old);}catch(const Error&){adb.check();return adb.recover_target(old);}};if(need_full_watch){result=run_full();}else{try{result=adb.watch_target_light(old);const bool same_live=result.value("process_alive",false)&&result.value("boot_id","")==old.value("boot_id","")&&result.value("pid",json(nullptr))==old.value("pid",json(nullptr))&&result.value("process_start_ticks",json(nullptr))==old.value("process_start_ticks",json(nullptr))&&result.value("uid",json(nullptr))==old.value("uid",json(nullptr));if(!same_live&&result.value("boot_id","")==old.value("boot_id",""))result=run_full();}catch(const Error&){adb.check();result=run_full();}}result["watch_sequence"]=dec(sequence);result["watch_session"]=watch_session;result["watch_cost_detail"]=adb.task()->costs->snapshot();return result;});target_watch_task_=task;target_watch_busy_=true;
}
 if((active(lifecycle_)||operation_active())&&now>=last_push_&&now-last_push_>=200000000ULL)emit();}
void Coordinator::input_closed(){cancel_final_summary();if(operation_active())fail_start("failed","宿主连接已关闭",host_now_ns());if(active(lifecycle_))stop("core_interrupted",host_now_ns());else shutdown_=true;wake_->notify();}
}
