#include "perfcat/frame_collector.hpp"
#include "perfcat/helper_client.hpp"
#include "perfcat/pfcs_client.hpp"
#include "perfcat/pc_frame_reference.hpp"
#include <regex>
#include <sstream>
#include "perfcat/observations.hpp"
#include "perfcat/frametimeline.hpp"
#include "perfcat/frame_time.hpp"
#include "perfcat/frame_selection.hpp"
#include "perfcat/frame_fast_context.hpp"
#include "perfcat/frame_layer_proto.hpp"
#include "perfcat/frame_diagnostics.hpp"
#include <cstdlib>
#include <deque>
#include <future>
namespace perfcat {
std::vector<json> frame_poll_samples(const helper::FramePollResult& result,const json& metadata){
 std::vector<json> samples;
 auto append=[&](const std::vector<uint64_t>&times,bool gap,bool baseline,const std::string&reason,std::optional<helper::FrameWindow>window){
  auto raw=metadata;raw["new_presented_ns"]=json::array();for(auto time:times)raw["new_presented_ns"].push_back(dec(time));
  raw["gap"]=gap;raw["context_baseline"]=baseline;raw["reason"]=reason;raw["window"]=nullptr;
  if(window)raw["window"]={{"start_ns",dec(window->start_ns)},{"end_ns",dec(window->end_ns)},{"complete",window->complete}};
  raw["refresh_period_ns"]=dec(result.refresh_ns);raw["invalid_latency_rows"]=result.invalid_rows;
  raw["poll_gap"]=result.gap;raw["poll_reason"]=result.reason;
  raw["collection_delay"]={{"threshold_ns",dec(result.delay_warning_ns)},{"query_duration_ns",dec(result.query_duration_ns)},{"completion_gap_ns",dec(result.completion_gap_ns)},{"query_delayed",result.query_delayed},{"poll_delayed",result.poll_delayed}};
  if(samples.empty()&&(result.query_delayed||result.poll_delayed))raw["collection_warning"]="frame_collection_delayed";
  samples.push_back(std::move(raw));
 };
 if(result.runs.empty())append(result.raw_new_presented_ns,result.gap,result.context_baseline,result.reason,result.window);
 else for(const auto&run:result.runs){
  if(run.presented_ns.empty())continue;
  if(!run.continues_previous){
   append({run.presented_ns.front()},true,false,result.reason,{});
   // The missing history ends at this retained frame, not at query receipt.
   // A subsequent sample from this same poll may cover the remaining suffix.
   samples.back()["gap_end_ns"]=dec(run.presented_ns.front());
  }
  if(run.presented_ns.size()>1)append(std::vector<uint64_t>(run.presented_ns.begin()+1,run.presented_ns.end()),false,false,
   run.continues_previous?"verified_overlap":"verified_retained_rows",helper::FrameWindow{run.presented_ns.front(),run.presented_ns.back(),true});
 }
 return samples;
}
namespace {
struct ClockMap {int64_t lower{},upper{};uint64_t requested{},received{},mono{},boot{};};
ClockMap clock_sample(const Adb&adb,const std::string&serial,const std::string&path,const std::string&boot_id,bool force=false){
 auto value=helper_clock_map(serial,path,&adb,force,boot_id);ClockMap map;map.requested=number(value,"host_request_ns");map.received=number(value,"host_response_ns");map.mono=number(value,"device_mono_ns");map.boot=number(value,"device_boot_ns");map.lower=std::stoll(value.at("offset_lower_ns").get<std::string>());map.upper=std::stoll(value.at("offset_upper_ns").get<std::string>());return map;
}
std::string shell_quote(const std::string&value){std::string result="'";for(char c:value){if(c=='\'')result+="'\\''";else result+=c;}return result+"'";}
std::string frame_query(const Adb&adb,const std::string&serial,const std::string&script,uint32_t timeout_ms,const FrameStop*stop=nullptr,size_t limit=4*1024*1024){
 adb.check();adb.cost("requests");adb.cost("adb_smart_socket_requests");auto deadline=host_now_ns()+uint64_t(timeout_ms)*1000000ULL;
 // The same authenticated local ADB server transport as the resource helper.
 // AdbStream quotes each argv item; pass the shell script without extra quotes.
 // Use the query budget for the handshake too. The former 500ms cap aborted
 // recoverable Wi-Fi delays before the 1.5/3s query deadline was reached.
 AdbStream stream(serial,{"sh","-c",script},timeout_ms,[&]{
  if(stop&&stop->expired(host_now_ns()))throw Error("frame_stop_timeout","停止排空达到时限，未闭合尾段保留为未知");
  return adb.cancelled()||host_now_ns()>=deadline;
 },adb.stream_port(),adb.stream_host());std::string output;std::vector<uint8_t>bytes;
 while(host_now_ns()<deadline){
  adb.check();if(stop&&stop->expired(host_now_ns())){stream.terminate();throw Error("frame_stop_timeout","停止排空达到时限，未闭合尾段保留为未知");}
  if(stream.read(bytes,10)){if(output.size()+bytes.size()>limit)throw Error("frame_query_limit","帧来源输出超过单次读取上限");output.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());}
  else if(stream.exited()){if(!stream.error_text().empty())throw Error("frame_query",stream.error_text());adb.cost("response_bytes",output.size());return output;}
 }
 stream.terminate();throw Error("frame_query_timeout","帧来源查询超时，连续性窗口已关闭");
}
enum class FrameTransportMode { unknown, pfcs_v2, native_v1, legacy_shell };
struct FramePollContext {
 FrameDiagnostics diagnostics;
 fs::path helper_path;
 std::string helper_sha256;
 bool inactive=false;
 uint64_t full_at=0,refresh_ns=0;
 FrameAdapterPreference adapter;
 helper::LayerEvidence previous;
 bool enabled=std::getenv("PERFCAT_FRAME_FULL_CONTEXT")==nullptr;
 bool force_legacy=std::getenv("PERFCAT_FRAME_LEGACY_CONTEXT")!=nullptr;
 FrameTransportMode transport_mode=FrameTransportMode::unknown;
 bool power_proto_enabled=false;
 bool window_filter_enabled=false;
 std::unique_ptr<PfcsFrameStream> pfcs;
 bool pfcs_unreaped=false;
 uint32_t pfcs_unreaped_count=0;
 bool pfcs_close_exit_missing=false;
 std::string frame_hint_key;
 FramePollContext(const Adb& adb,const fs::path& helper,const json& target,uint64_t generation,const std::string& operation)
  :diagnostics(adb.frame_diagnostics(),helper,target,generation,operation),helper_path(helper){
  const uint64_t now=host_now_ns();
  diagnostics.begin(now);
  if(force_legacy)transport_mode=FrameTransportMode::legacy_shell;
  if(target.is_object()){
   const auto s=target.value("serial",std::string()),b=target.value("boot_id",std::string()),
              p=target.value("package",std::string()),pid=target.value("pid",std::string()),
              st=target.value("process_start_ticks",std::string());
   if(!s.empty()&&!b.empty()&&!p.empty()&&!pid.empty()&&!st.empty()){
    frame_hint_key=s+"/"+b+"/"+p+"/"+pid+"/"+st;
    if(auto task=adb.task();task&&task->deployment){
     std::lock_guard lock(task->deployment->mutex);
     if(auto it=task->deployment->frame_hints.find(frame_hint_key);it!=task->deployment->frame_hints.end()){
      const auto& h=it->second;
      const auto manual=selected_frame_layer(target);
      if(now>=h.observed_host_ns&&now-h.observed_host_ns<60000000000ULL&&(manual.empty()||manual==h.layer_name)){
       previous.adapter=h.adapter;
       previous.owner_evidence=h.owner_evidence;
       previous.layer_name=h.layer_name;
       previous.layer_id=h.layer_id;
       adb.cost("frame_read_hint_hits");
      }
     }
    }
   }
  }
 }
 void pump_lease(const Adb& adb){
  if(pfcs&&pfcs->alive()){
   pfcs->maybe_renew_lease(adb);
   if(!pfcs->alive())(void)close_stream(50);
  }
 }
 void note_pfcs_exit(const std::optional<PfcsExit>& ex,bool require_exit){
  if(!ex){
   if(require_exit)pfcs_close_exit_missing=true;
   return;
  }
  if(ex->unreaped_count>0||(ex->flags&PFCS_FLAG_UNREAPED_DESCENDANT)){
   pfcs_unreaped=true;
   pfcs_unreaped_count=std::max<uint32_t>(pfcs_unreaped_count,std::max<uint32_t>(1u,ex->unreaped_count));
  }
 }
 std::optional<PfcsExit> close_stream(uint32_t budget_ms=200){
  std::optional<PfcsExit> ex;
  if(pfcs){
   ex=pfcs->close(budget_ms);
   pfcs.reset();
   note_pfcs_exit(ex,true);
  }
  return ex;
 }
 bool pfcs_cleanup_unverified()const{return pfcs_unreaped||pfcs_close_exit_missing;}
};
bool valid_pfcs_session(const std::string& s){
 if(s.empty()||s.size()>PFCS_MAX_SESSION_LEN)return false;
 return std::all_of(s.begin(),s.end(),[](unsigned char c){return std::isalnum(c)||c=='_'||c=='-';});
}
std::vector<json> poll(const Adb&adb,const json&t,uint64_t generation,helper::SurfaceFlingerReference&reference,ClockMap&clock,const std::string&path,FrameSelectionGuard&selection_guard,FramePollContext&state,const FrameStop*stop=nullptr,FrameLayerObservation*discovery=nullptr,uint64_t deadline=0){
 auto begin=host_now_ns();if(!deadline)deadline=begin+3000000000ULL;
 if(stop){const auto cut=stop->cutoff.load();if(cut&&cut+frame_stop_budget_ns<deadline)deadline=cut+frame_stop_budget_ns;}
 auto& batch=state.diagnostics.begin(begin);
 if(discovery)*discovery={};
 const auto remaining=[&](uint32_t cap){
  adb.check();
  if(stop&&stop->expired(host_now_ns()))throw Error("frame_stop_timeout","停止排空达到时限，未闭合尾段保留为未知");
  auto now=host_now_ns();
  if(now>=deadline)throw Error("frame_query_timeout","本批读取已达到总时限");
  return static_cast<uint32_t>(std::min<uint64_t>(cap,(deadline-now+999999)/1000000));
 };
 selection_guard.verify(t,{}); // A persisted loss/process rebind precedes applicability checks.
 auto serial=t.at("serial").get<std::string>();
 if(state.transport_mode==FrameTransportMode::unknown){
  if(state.helper_sha256.empty()&&!state.helper_path.empty()&&fs::is_regular_file(state.helper_path)){
   state.helper_sha256=adb.component_hash(state.helper_path);
  }
  auto caps=probe_helper_capabilities(adb,serial,path,t.value("boot_id",std::string()),state.helper_sha256);
  if(caps.features.contains("frame_stream_v2")){
   state.transport_mode=FrameTransportMode::pfcs_v2;
   state.power_proto_enabled=caps.features.contains("power_proto");
   state.window_filter_enabled=caps.features.contains("window_filter_v1");
  }else if(caps.legacy){
   state.transport_mode=FrameTransportMode::legacy_shell;
   adb.cost("frame_legacy_helper_fallbacks");
  }else{
   state.transport_mode=FrameTransportMode::native_v1;
   adb.cost("frame_stream_v2_fallbacks");
  }
 }
 const bool use_pfcs=(state.transport_mode==FrameTransportMode::pfcs_v2);
 const bool use_native_v1=(state.transport_mode==FrameTransportMode::native_v1);
 const bool proto=!state.inactive&&begin>=state.adapter.retry_at;
 const bool fast=!discovery&&!proto&&state.enabled&&state.full_at&&begin-state.full_at<2000000000ULL&&state.previous.owner_evidence=="direct_layer_pid_uid"&&state.previous.adapter=="sf_flat_tree_v1";
 const bool speculative_latency=!state.inactive&&state.enabled&&!state.previous.layer_name.empty();
 const auto token="PERFCAT_"+unique_id();
 auto& context=batch.inputs;
 unsigned context_requests=0,parallelism=1;
 std::string context_backend="legacy_shell_batch";
 std::string transport_name="adb_smart_socket_exec";
 size_t context_batch_bytes=0;

 auto validate_clock=[&](const std::string&text){std::istringstream input(text);uint64_t boot{},mono{};if(!(input>>boot>>mono))throw Error("clock_unavailable","本次帧查询缺少设备时钟证据");
  if(frame_clock_discontinuity(clock.boot,clock.mono,boot,mono)){reference.reset();clock=clock_sample(adb,serial,path,t.value("boot_id",""),true);throw Error("clock_rebased","检测到设备休眠；已重建时钟映射和帧连续性基线");}
 };

 auto exec_pfcs_batch=[&](uint32_t mask,const std::string& lat_layer,uint32_t cap_ms,const std::string& win_filter={})->PfcsBatchResponse{
  if(!state.pfcs||!state.pfcs->alive()||state.pfcs->stop_sent()){
   if(state.pfcs)(void)state.close_stream(200);
   auto sess=fs::path(path).parent_path().filename().string();
   if(!valid_pfcs_session(sess))sess="pfcs_"+unique_id();
   try{
    state.pfcs=std::make_unique<PfcsFrameStream>(adb,serial,path,sess,remaining(1500),stop);
   }catch(const Error& e){
    if(e.code=="helper_protocol"||frame_transport_failure(e.code))state.pfcs_close_exit_missing=true;
    throw;
   }
  }
  try{
   auto resp=state.pfcs->request_batch(adb,static_cast<uint32_t>(number(t,"pid")),mask,lat_layer,remaining(cap_ms),stop,win_filter);
   ++context_requests;
   context_batch_bytes+=resp.raw_bytes;
   adb.cost("device_source_reads",resp.sections.size());
   adb.cost("frame_pfcs_batch_queries");
   adb.cost("frame_pfcs_commands",resp.command_count);
   return resp;
  }catch(const Error& e){
   if(e.code=="pfcs_worker_unreaped"){
    (void)state.close_stream(50);
    state.pfcs_unreaped=true;
    state.pfcs_unreaped_count=std::max<uint32_t>(1u,state.pfcs_unreaped_count);
   }else if(frame_transport_failure(e.code)||e.code=="helper_protocol"||(state.pfcs&&!state.pfcs->alive())){
    (void)state.close_stream(50);
   }
   throw;
  }catch(...){
   if(state.pfcs&&!state.pfcs->alive())(void)state.close_stream(50);
   throw;
  }
 };
 auto store_pfcs_sections=[&](const PfcsBatchResponse& resp,bool record_order){
  for(const auto& [sec_id,sec]:resp.sections){
   const char* name=pfcs_section_name(sec_id);
   if(!name)continue;
   if(record_order)batch.meta["read_order"].push_back(name);
   if(sec.status==PFCS_STATUS_OK){
    context[name]=sec.data;
    context.erase(std::string(name)+":error");
   }else if(sec_id==PFCS_SEC_PROCESS&&sec.status==PFCS_STATUS_MISSING){
    context["process"]="";
    context["process:error"]=sec.data.empty()?"No such file or directory":sec.data;
   }else{
    context[name]="";
    context[std::string(name)+":error"]=pfcs_status_name(sec.status);
   }
  }
 };

 bool used_window_filter=false;
 if(use_pfcs){
  adb.cost(state.inactive?"frame_conditions_only_queries":proto?"frame_proto_context_queries":fast?"frame_fast_context_queries":"frame_full_context_queries");
  uint32_t mask=PFCS_SEC_BIT(PFCS_SEC_PROCESS)|PFCS_SEC_BIT(PFCS_SEC_ACTIVITY)|
                (state.power_proto_enabled?PFCS_SEC_BIT(PFCS_SEC_POWER_PROTO):PFCS_SEC_BIT(PFCS_SEC_POWER_TEXT));
  if(!state.inactive&&!fast)mask|=PFCS_SEC_BIT(PFCS_SEC_LAYERS);
  if(!state.inactive&&proto){
   mask|=PFCS_SEC_BIT(PFCS_SEC_SF_PROTO);
   if(state.previous.adapter=="sf_layers_proto_v1"){
    // When previous poll proved ownership via window text session, skip redundant
    // window --proto (saves a full system_server WM lock + proto serialization every poll).
    if(state.previous.owner_evidence=="surface_proto_parent_and_wm_text_session")mask|=PFCS_SEC_BIT(PFCS_SEC_WINDOWS);
    else if(state.previous.owner_evidence.starts_with("surface_proto_parent_"))mask|=PFCS_SEC_BIT(PFCS_SEC_WM_PROTO);
   }
  }
  if(!state.inactive&&!proto){
   mask|=PFCS_SEC_BIT(PFCS_SEC_METADATA);
   if(!fast)mask|=PFCS_SEC_BIT(PFCS_SEC_WINDOWS);
  }
  if(speculative_latency)mask|=PFCS_SEC_BIT(PFCS_SEC_LATENCY);
  std::string win_filter;
  if(state.window_filter_enabled&&!state.inactive&&proto&&(mask&PFCS_SEC_BIT(PFCS_SEC_WINDOWS))){
   const auto pkg=t.value("package",std::string());
   if(!pkg.empty()&&pkg.size()<=PFCS_MAX_WINDOW_FILTER&&
      std::all_of(pkg.begin(),pkg.end(),[](unsigned char ch){return std::isalnum(ch)||ch=='.'||ch=='_'||ch=='-'||ch=='/';})){
    win_filter=pkg;
    used_window_filter=true;
   }
  }
  auto resp=exec_pfcs_batch(mask,speculative_latency?state.previous.layer_name:"",PFCS_DEFAULT_DEADLINE_MS,win_filter);
  context_backend=pfcs_backend_name(resp.backend_id);
  parallelism=std::max<unsigned>(1,resp.parallelism);
  transport_name="adb_smart_socket_pfcs_v2";
  context["clock_before"]=dec(resp.boot_before)+" "+dec(resp.mono_before)+"\n";
  context["clock_after"]=dec(resp.boot_after)+" "+dec(resp.mono_after)+"\n";
  batch.meta["read_order"].push_back("clock_before");
  store_pfcs_sections(resp,true);
  batch.meta["read_order"].push_back("clock_after");
  if(speculative_latency)batch.meta["speculative_layer"]=layer_details(state.previous);
 }else{
  std::vector<std::pair<std::string,std::string>>commands={
   {"clock_before",path+" --clock-text"},{"activity","dumpsys activity activities"},{"power","dumpsys power"},
   {"process","cat /proc/"+dec(number(t,"pid"))+"/stat 2>&1"}};
  if(!state.inactive&&!fast)commands.push_back({"layers","dumpsys SurfaceFlinger --list"});
  if(!state.inactive&&!proto)commands.push_back({"metadata","dumpsys SurfaceFlinger"});
  if(!state.inactive&&!fast&&!proto)commands.push_back({"windows","dumpsys window windows"});
  if(speculative_latency)commands.push_back({"latency","dumpsys SurfaceFlinger --latency "+shell_quote(state.previous.layer_name)});
  commands.push_back({"clock_after",path+" --clock-text"});
  adb.cost(state.inactive?"frame_conditions_only_queries":proto?"frame_proto_context_queries":fast?"frame_fast_context_queries":"frame_full_context_queries");adb.cost("device_source_reads",commands.size());
  std::string script;std::vector<std::string>names;for(const auto&[name,command]:commands){names.push_back(name);script+="echo "+token+":"+name+"; "+command+"; perfcat_status=$?; echo; echo "+token+":end:"+name+":$perfcat_status; ";}
  std::string context_raw;
  const auto query_context=[&](const std::string&command){++context_requests;auto raw=frame_query(adb,serial,command,remaining(3000),stop);raw.erase(std::remove(raw.begin(),raw.end(),'\r'),raw.end());return raw;};
  if(use_native_v1){
   const auto session=fs::path(path).parent_path().filename().string();
   auto command="exec "+shell_quote(path)+" --frame-context --session "+shell_quote(session)+" --token "+shell_quote(token)+" --pid "+dec(number(t,"pid"))+" --mode "+(state.inactive?"conditions":proto?"inventory":fast?"fast":"full");
   if(speculative_latency)command+=" --latency-layer "+shell_quote(state.previous.layer_name);
   context_raw=query_context(command);
   auto cost=native_frame_context_cost(context_raw,token);
   if(!cost||cost->commands!=commands.size()-3)throw Error("helper_protocol","设备帧状态批次协议响应无效");
   parallelism=cost->parallelism;context_backend="native_bounded_v1";adb.cost("frame_native_context_queries");adb.cost("frame_native_commands",cost->commands);
  }else context_raw=query_context(script);
  context_batch_bytes=context_raw.size();
  context=frame_context_sections(context_raw,token,names);
  batch.meta["read_order"]=names;
  if(speculative_latency)batch.meta["speculative_layer"]=layer_details(state.previous);
 }
 auto context_end=host_now_ns();
 validate_clock(context["clock_before"]);validate_clock(context["clock_after"]);
 auto conditions=frame_context_conditions(context,t,begin);
 // If power --proto lacked valid field 3 (wakefulness), fall back to text dumpsys power.
 if(use_pfcs&&state.power_proto_enabled&&conditions["screen_on"].is_null()&&!context.contains("power")){
  adb.cost("frame_power_proto_fallbacks");
  auto ptxt=exec_pfcs_batch(PFCS_SEC_BIT(PFCS_SEC_POWER_TEXT),"",1000);
  store_pfcs_sections(ptxt,true);
  conditions=frame_context_conditions(context,t,begin);
  if(!conditions["screen_on"].is_null()||(context.contains("power_proto:error")&&context.at("power_proto:error")!="timeout"))state.power_proto_enabled=false;
 }
 if(conditions["foreground"]==false||conditions["screen_on"]==false||conditions["process_alive"]==false){batch.meta["not_applicable"]=true;batch.meta["cause"]=conditions["process_alive"]==false?"process_gone":conditions["screen_on"]==false?"screen_off":"target_background";reference.reset();state.inactive=true;state.previous={};state.full_at=0;return {json{{"new_presented_ns",json::array()},{"window",nullptr},{"gap",false},{"context_baseline",true},{"not_applicable",true},{"reason",conditions["process_alive"]==false?"只读证据确认原主进程实例不存在":conditions["screen_on"]==false?"只读证据确认屏幕关闭":"只读证据确认目标不在前台"},{"condition_evidence",conditions},{"source","surfaceflinger_latency_experimental_v1"},{"clock_mapping",{{"offset_lower_ns",std::to_string(clock.lower)},{"offset_upper_ns",std::to_string(clock.upper)}}}}};}
 if(state.inactive){
  state.inactive=false;
  return poll(adb,t,generation,reference,clock,path,selection_guard,state,stop,discovery,deadline);
 }
 batch.meta["stage"]="selection";batch.meta["mode"]=fast?"fast":proto?"proto":"text";
 FrameLayerObservation inspection;
 if(fast){
  batch.meta["previous"]=layer_details(state.previous);
  auto fresh=fast_frame_evidence(context["metadata"],t,state.previous);
  if(!fresh||context.contains("metadata:error")||context.contains("latency:error")){
   state.full_at=0;state.previous={};adb.cost("frame_context_fallbacks");
   return poll(adb,t,generation,reference,clock,path,selection_guard,state,stop,discovery,deadline);
  }
  inspection.selected=*fresh;inspection.candidates.push_back(*fresh);
 }else if(proto){
  if(use_pfcs){
   auto check_perm=[&](const std::string& key){
    auto it=context.find(key);
    if(it!=context.end()&&(it->second.starts_with("Permission Denial")||it->second.starts_with("Permission denied")))
     throw Error("proto_permission_denied","普通 shell 无权读取系统快照");
   };
   const auto pfcs_read_service=[&](const std::string& key,const std::string&){
    if(context.contains(key+":error"))throw Error(context.at(key+":error"),"本批系统服务读取失败");
    if(context.contains(key)){check_perm(key);return;}
    uint32_t bit=0;
    if(key=="sf_proto")bit=PFCS_SEC_BIT(PFCS_SEC_SF_PROTO);
    else if(key=="wm_proto")bit=PFCS_SEC_BIT(PFCS_SEC_WM_PROTO);
    else if(key=="windows")bit=PFCS_SEC_BIT(PFCS_SEC_WINDOWS);
    else if(key=="metadata")bit=PFCS_SEC_BIT(PFCS_SEC_METADATA);
    else throw Error("frame_context","未知 PFCS 系统服务段: "+key);
    auto extra=exec_pfcs_batch(bit,"",1000);
    store_pfcs_sections(extra,true);
    if(context.contains(key+":error"))throw Error(context.at(key+":error"),"本批系统服务读取失败");
    check_perm(key);
   };
   bool resolved_via_filter=false;
   if(used_window_filter&&!context.contains("layers:error")){
    bool filter_certified=false;
    FrameLayerObservation probe_obs;
    const bool filtered_had_window=context.contains("windows")&&!context.contains("windows:error")&&
                                   context.at("windows").find("Window #")!=std::string::npos;
    if(context.contains("windows")&&!context.contains("windows:error")&&
       context.contains("sf_proto")&&!context.contains("sf_proto:error")&&
       context.contains("layers")){
     try{
      check_perm("sf_proto");
      check_perm("windows");
      probe_obs=observe_proto_layers(context.at("sf_proto"),context.at("layers"),
       context.contains("wm_proto")&&!context.contains("wm_proto:error")?context.at("wm_proto"):"",t,context.at("windows"));
      filter_certified=probe_obs.missing_evidence.empty()&&probe_obs.selected.owner_verified;
     }catch(const Error&){}
    }
    if(filter_certified){
     state.adapter.fallback_reason.clear();
     inspection=std::move(probe_obs);
     resolved_via_filter=true;
    }else{
     adb.cost("frame_window_filter_fallbacks");
     auto full_win=exec_pfcs_batch(PFCS_SEC_BIT(PFCS_SEC_WINDOWS),"",1000,"");
     store_pfcs_sections(full_win,true);
     inspection=resolve_structured_layers(context,t,state.adapter,begin,batch.meta,pfcs_read_service);
     resolved_via_filter=true;
     const bool full_has_window=context.contains("windows")&&!context.contains("windows:error")&&
                                context.at("windows").find("Window #")!=std::string::npos;
     if(inspection.selected.owner_verified||(!filtered_had_window&&full_has_window)){
      state.window_filter_enabled=false;
     }
    }
   }
   if(!resolved_via_filter){
    inspection=resolve_structured_layers(context,t,state.adapter,begin,batch.meta,pfcs_read_service);
   }
  }else{
   const auto marker=token+"_exit_";
   const auto fetch=[&](const std::string& command){
    return frame_query(adb,serial,"dumpsys -t 1 "+command+"; printf '"+marker+"%d' \"$?\"",remaining(1000),stop,1024*1024+128);
   };
   const auto account=[&](const std::string& key){
    batch.meta["read_order"].push_back(key);adb.cost("device_source_reads");++context_requests;
   };
   const auto accept=[&](const std::string& key,std::string reply){
    context[key]=service_payload(std::move(reply),marker,&context[key]);
    if(context[key].starts_with("Permission Denial")||context[key].starts_with("Permission denied"))throw Error("proto_permission_denied","普通 shell 无权读取系统快照");
   };
   // Prior evidence chooses which independent services to request together.
   // Only this poll's exact inventory, ancestry, session and latency are used.
   if(state.previous.adapter=="sf_layers_proto_v1"&&state.previous.owner_evidence.starts_with("surface_proto_parent_")){
    std::vector<std::pair<std::string,std::future<std::string>>> pending;
    const auto request=[&](const std::string& key,const std::string& command){account(key);pending.emplace_back(key,std::async(std::launch::async,fetch,command));};
    request("sf_proto","SurfaceFlinger --proto");
    if(state.previous.owner_evidence=="surface_proto_parent_and_wm_text_session")request("windows","window windows");
    else request("wm_proto","window --proto");
    for(auto& [key,response]:pending)try{accept(key,response.get());}catch(const Error& e){context[key+":error"]=e.code;}
    adb.check();if(stop&&stop->expired(host_now_ns()))throw Error("frame_stop_timeout","帧源读取达到停止时限");
   }
   const auto read_service=[&](const std::string& key,const std::string& command){
    if(context.contains(key+":error"))throw Error(context.at(key+":error"),"本批系统服务读取失败");
    if(context.contains(key))return;
    account(key);
    try{accept(key,fetch(command));}
    catch(const Error& e){context[key+":error"]=e.code;if(adb.cancelled())throw Error("operation_cancelled","帧源读取已取消");throw;}
   };
   inspection=resolve_structured_layers(context,t,state.adapter,begin,batch.meta,read_service);
  }
  if(!state.adapter.fallback_reason.empty())adb.cost("frame_proto_fallbacks");
 }else inspection=observe_frame_layers(context,t);
 context_end=host_now_ns();
 if(discovery)*discovery=inspection;
 const auto& evidence=inspection.selected;
 batch.meta["candidates"]=json::array();for(const auto& candidate:inspection.candidates)batch.meta["candidates"].push_back(layer_details(candidate));
 batch.meta["selected"]=layer_details(evidence);
 selection_guard.verify(t,evidence);
 if(!evidence.owner_verified||!evidence.visible){batch.meta["cause"]=evidence.reason;throw Error("frame_target",frame_target_reason(evidence.reason)+" ["+evidence.reason+"]");}
 batch.meta["stage"]="latency";batch.meta["read_order"].push_back("verified_latency");
 const std::string source="surfaceflinger_latency_experimental_v1";
 conditions["owner_verified"]=true;conditions["visible"]=true;
 auto frame_target=frame_identity(t,generation,evidence);
 auto latency_script="dumpsys -t 1 SurfaceFlinger --latency "+shell_quote(evidence.layer_name)+"; echo "+token+"; "+path+" --clock-text";
 std::string latency;
 // A full refresh can batch the previous layer's read too, but may consume it
 // only after this query independently proves the same name and instance.
 const bool batched=speculative_latency&&!context.contains("latency:error")&&evidence.layer_name==state.previous.layer_name&&evidence.layer_id==state.previous.layer_id;
 if(batched)latency=context.at("latency");
 else if(use_pfcs){
  auto lresp=exec_pfcs_batch(PFCS_SEC_BIT(PFCS_SEC_LATENCY),evidence.layer_name,1200);
  context["latency_clock_before"]=dec(lresp.boot_before)+" "+dec(lresp.mono_before)+"\n";
  context["latency_clock_after"]=dec(lresp.boot_after)+" "+dec(lresp.mono_after)+"\n";
  validate_clock(context["latency_clock_before"]);validate_clock(context["latency_clock_after"]);
  const auto& sec=lresp.sections.at(PFCS_SEC_LATENCY);
  if(sec.status!=PFCS_STATUS_OK){context["latency:error"]=pfcs_status_name(sec.status);throw Error("frame_context","独立帧读取失败: "+pfcs_status_name(sec.status));}
  latency=sec.data;adb.cost("frame_pfcs_latency_queries");
 }else if(use_native_v1){
  const auto session=fs::path(path).parent_path().filename().string();
  const auto command="exec "+shell_quote(path)+" --frame-context --session "+shell_quote(session)+" --token "+shell_quote(token)+" --pid "+dec(number(t,"pid"))+" --mode latency --latency-layer "+shell_quote(evidence.layer_name);
  auto raw=frame_query(adb,serial,command,remaining(1500),stop);raw.erase(std::remove(raw.begin(),raw.end(),'\r'),raw.end());
  const auto cost=native_frame_context_cost(raw,token);if(!cost||cost->commands!=1||cost->parallelism!=1)throw Error("frame_context","独立帧读取的执行数量无效");
  auto fields=frame_context_sections(raw,token,{"clock_before","latency","clock_after"});
  context["latency_clock_before"]=fields.at("clock_before");context["latency_clock_after"]=fields.at("clock_after");
  validate_clock(fields.at("clock_before"));validate_clock(fields.at("clock_after"));
  if(fields.contains("latency:error"))throw Error("frame_context","独立帧读取失败");
  latency=fields.at("latency");adb.cost("frame_native_latency_queries");adb.cost("device_source_reads",3);
 }else{latency=frame_query(adb,serial,latency_script,remaining(1500),stop);auto clock_marker=latency.rfind(token);if(clock_marker==std::string::npos)throw Error("clock_unavailable","帧读取末尾缺少时钟证据");context["latency_clock_after"]=latency.substr(clock_marker+token.size());validate_clock(context["latency_clock_after"]);latency.resize(clock_marker);adb.cost("device_source_reads",2);}
 if(!fast)state.full_at=begin;
 state.previous=evidence;
 auto end=host_now_ns();const bool conditions_verified=frame_conditions_observed(conditions);
 if(!state.frame_hint_key.empty()&&evidence.owner_verified&&evidence.visible){
  if(auto task=adb.task();task&&task->deployment){
   std::lock_guard lock(task->deployment->mutex);
   task->deployment->frame_hints[state.frame_hint_key]={evidence.adapter,evidence.owner_evidence,evidence.layer_name,evidence.layer_id,end};
  }
 }
 context["latency"]=std::move(latency);batch.meta["end_ns"]=dec(end);batch.meta["conditions_verified"]=conditions_verified;batch.meta["conditions"]=conditions;
 auto result=reference.accept(frame_target,evidence,context.at("latency"),begin,end,conditions_verified);
 batch.meta["stage"]="continuity";batch.meta["cause"]=result.reason;
 json raw={{"layer_name",evidence.layer_name},{"layer_id",dec(evidence.layer_id)},{"layer_adapter",evidence.adapter},{"layer_owner_evidence",evidence.owner_evidence},{"layer_selection_mode",selected_frame_layer(t).empty()?"automatic":"manual"},{"read_start_host_ns",dec(begin)},{"read_end_host_ns",dec(end)},{"source",source},{"time_domain","device_monotonic"},{"condition_evidence",conditions},
   {"query_timing",{{"context_ns",dec(context_end-begin)},{"latency_and_parse_ns",dec(end-context_end)},{"adb_round_trips",use_pfcs?context_requests:(context_requests+(batched?0:1))},{"context_mode",fast?"fresh_sf_direct_owner":batch.meta.at("mode").get<std::string>()},{"context_backend",context_backend},{"device_command_parallelism",parallelism},{"transport",transport_name}}},
  {"clock_mapping",{{"host_request_ns",dec(clock.requested)},{"host_response_ns",dec(clock.received)},{"device_mono_ns",dec(clock.mono)},{"device_boot_ns",dec(clock.boot)},{"offset_lower_ns",std::to_string(clock.lower)},{"offset_upper_ns",std::to_string(clock.upper)},{"clock_resolution_allowance_ns","16000000"}}}};
 state.refresh_ns=result.refresh_ns;
 auto clock_pair=[&](const char* key){std::istringstream in(context.at(key));uint64_t boot=0,mono=0;in>>boot>>mono;return std::pair{boot,mono};};
 auto [boot_before,mono_before]=clock_pair(context.contains("latency_clock_before")?"latency_clock_before":"clock_before");
 auto [boot_after,mono_after]=clock_pair(context.contains("latency_clock_after")?"latency_clock_after":"clock_after");
 raw["batch_clock_bounds"]={{"boot_before",dec(boot_before)},{"mono_before",dec(mono_before)},{"boot_after",dec(boot_after)},{"mono_after",dec(mono_after)}};
 batch.meta["invalid_row_values"]=raw["invalid_row_values"]={{"zero_rows",result.zero_rows},{"pending_max_rows",result.pending_max_rows},{"duplicate_rows",result.duplicate_rows}};
 raw["layer_fallback_reason"]=state.adapter.fallback_reason;
 size_t payload=0;for(auto& [key,bytes]:context)if(!key.ends_with(":error"))payload+=bytes.size();
 raw["query_timing"]["input_bytes"]=payload;raw["query_timing"]["context_batch_bytes"]=context_batch_bytes;
 if(stop&&(result.gap||result.reason=="no_new_frame_live_window_unproven")&&!result.context_baseline)raw["frame_diagnostics"]=state.diagnostics.failure("continuity",result.reason);
 return frame_poll_samples(result,raw);
}
}
std::string frame_probe_failure_reason(const std::string&reason,uint64_t query_ns){
 std::string message=reason=="baseline_required"?"帧源基线刚建立或发生重置，尚未取得连续帧区间":reason=="no_new_frame_live_window_unproven"?"未取得新呈现及健康空窗口证据，不能认定零FPS":reason=="overlap_anchor_missing"?"帧历史缺少上批锚点，且未取得可独立验证的区间":reason=="invalid_rows_between_presentations"?"呈现记录之间存在无效行，连续性已分段":reason;
 return message+" ["+reason+"]; second_query_ms="+std::to_string(query_ns/1000000ULL);
}
static json probe_frames_impl(const Adb&adb,const fs::path&helper,const json&t,uint64_t generation,bool system_jank,const std::string&deployment,std::string&cleanup,FrameLayerObservation&discovery,FramePollContext&context_state,const std::function<void(json)>&basic_ready){
 auto serial=t.at("serial").get<std::string>();
 const auto boot_id=t.value("boot_id",std::string()),hw_serial=t.value("hardware_serial",std::string());
 adb.check();if(!fs::is_regular_file(helper))throw Error("helper_missing","手机采集组件缺失，请修复安装");
 cleanup="unconfirmed";
 try{
  auto path=adb.deploy(serial,deployment,helper,boot_id);
  auto clock=clock_sample(adb,serial,path,boot_id);helper::SurfaceFlingerReference reference;FrameSelectionGuard selection_guard;auto start=host_now_ns();auto first=poll(adb,t,generation,reference,clock,path,selection_guard,context_state,nullptr,&discovery);
  while(host_now_ns()<frame_poll_deadline(start,context_state.refresh_ns)){adb.check();std::this_thread::sleep_for(std::chrono::milliseconds(10));}
  auto second_samples=poll(adb,t,generation,reference,clock,path,selection_guard,context_state,nullptr,&discovery);
  auto verified=std::find_if(second_samples.begin(),second_samples.end(),[](const json&raw){return !raw["window"].is_null()&&!raw.value("gap",false);});
  if(verified==second_samples.end()){const auto&failed=second_samples.back();throw Error("frame_window",frame_probe_failure_reason(failed.value("reason","逐帧连续性未证实"),number(failed,"read_end_host_ns")-number(failed,"read_start_host_ns")));}
  const auto second=*verified;
  if(basic_ready)basic_ready({{"available",true},{"source",second.at("source")},{"layer_name",second.at("layer_name")},{"reason","已验证目标图层和连续呈现帧"}});
  json jank={{"available",false},{"source",frametimeline_source},{"reason","FrameTimeline 需要 Android 12/API31 及以上"}};
  if(system_jank&&number(t,"sdk")>=31)try{
   FrameTimelineStream trace(adb,t,deployment);std::vector<json>observations;auto until=host_now_ns()+4000000000ULL;
   uint64_t classified=0,total=0;
   auto check_evidence=[&]{
    classified=total=0;
    for(auto&raw:observations){trace.annotate(raw);for(const auto&item:raw.at("jank_annotations")){++total;if(item.at("jank").is_boolean())++classified;}}
   };
   while(classified<2&&host_now_ns()<until){
    adb.check();auto begun=host_now_ns();trace.pump();
    for(auto&raw:poll(adb,t,generation,reference,clock,path,selection_guard,context_state))
     if(!raw.at("window").is_null()&&!raw.value("gap",false))observations.push_back(std::move(raw));
    trace.pump();check_evidence();
    while(classified<2&&host_now_ns()<std::min(until,frame_poll_deadline(begun,context_state.refresh_ns))){adb.check();trace.pump();std::this_thread::sleep_for(std::chrono::milliseconds(20));}
   }
   until=host_now_ns()+700000000ULL;
   while(classified<2&&!observations.empty()&&host_now_ns()<until){
    adb.check();trace.pump();check_evidence();if(classified<2)std::this_thread::sleep_for(std::chrono::milliseconds(50));
   }
   auto evidence=trace.diagnostics();bool clean=trace.stop();
   jank={{"available",classified>=2&&clean},{"source",frametimeline_source},{"classified_frames",classified},{"presented_frames",total},{"classification_coverage",total?json(100.0*classified/total):json(nullptr)},{"evidence",evidence},{"reason",!clean?"FrameTimeline 探测任务清理未确认":classified>=2?"系统分类已与目标主图层呈现帧关联；实验支持，覆盖率与扰动待验收":number(evidence,"display_frames")>0&&number(evidence,"target_surface_frames")==0?"FrameTimeline 已输出系统显示帧，但当前游戏没有目标 SurfaceFrame 分类；可能受 SurfaceView/渲染路径支持限制":"未取得能与目标主图层呈现帧唯一关联的 FrameTimeline 分类"}};
  }catch(const Error&e){
   if(e.code=="helper_protocol"||e.code=="pfcs_worker_unreaped")throw;
   jank["reason"]=std::string("FrameTimeline 探测失败：")+e.what();
  }catch(const std::exception&e){jank["reason"]=std::string("FrameTimeline 探测失败：")+e.what();}
  (void)context_state.close_stream(200);
  if(context_state.pfcs_unreaped){
   throw Error("pfcs_worker_unreaped","设备端帧采集子进程组在停止时未能完全收净");
  }
  if(system_jank&&!cleanup_frametimeline(adb.cleanup_scope(),serial,deployment))throw Error("frametimeline_cleanup","FrameTimeline 探测清理未确认");
  adb.cleanup_scope().cleanup(serial,deployment,system_jank,boot_id,hw_serial);
  cleanup=context_state.pfcs_cleanup_unverified()?"unconfirmed":"confirmed";
  return {{"available",true},{"source",second["source"]},{"layer_name",second["layer_name"]},{"evidence",second},{"system_jank",jank},{"reason","当前手机只读探测通过；图形API、准确性与扰动尚待正式验收"}};
 }catch(...){(void)context_state.close_stream(200);try{if(!system_jank||cleanup_frametimeline(adb.cleanup_scope(),serial,deployment)){adb.cleanup_scope().cleanup(serial,deployment,system_jank,boot_id,hw_serial);if(!context_state.pfcs_cleanup_unverified())cleanup="confirmed";}}catch(...){}throw;}
}
json probe_frames(const Adb&adb,const fs::path&helper_path,const json&t,uint64_t generation,bool system_jank,std::string deployment,std::function<void(json)> basic_ready){
 if(deployment.empty())deployment="clock_probe_"+unique_id();std::string cleanup="not_required";json result={{"available",false},{"candidates",json::array()},{"cleanup",cleanup}};
 FrameLayerObservation discovery;FramePollContext state(adb,helper_path,t,generation,deployment);
 try{
  result=probe_frames_impl(adb,helper_path,t,generation,system_jank,deployment,cleanup,discovery,state,basic_ready);
 }catch(const Error&e){
  if(e.code=="frame_target"&&(!discovery.selected.owner_verified||!discovery.selected.visible)){
   result["error_code"]=e.code;result["reason_code"]=discovery.selected.reason;result["reason"]=frame_target_reason(discovery.selected.reason);
  }else{result["error_code"]=e.code;result["reason_code"]=e.code;result["reason"]=e.what();}
 }
 catch(const std::exception&e){result["error_code"]="frame_probe_failed";result["reason_code"]="frame_probe_failed";result["reason"]=e.what();}
 result["candidates"]=json::array();
 for(const auto& candidate:discovery.candidates)result["candidates"].push_back(layer_details(candidate));
 result["selection"]=layer_details(discovery.selected);result["layer_adapter"]=discovery.selected.adapter;
 result["layer_fallback_reason"]=state.adapter.fallback_reason;
 if(!result.value("available",false)){
  const auto& meta=state.diagnostics.current().meta;
  auto outer=result.value("error_code",result.value("reason_code","frame_probe_failed"));result["error_code"]=outer;
  auto cause=(outer=="frame_window"||outer=="frame_target")?meta.value("cause",outer):outer;
  result["reason_code"]=cause;
  if(!adb.cancelled()&&!meta.value("not_applicable",false))result["diagnostic"]=state.diagnostics.failure(meta.value("stage","probe"),cause);
 }
 if(!result.contains("layer_name")&&discovery.selected.owner_verified&&discovery.selected.visible)result["layer_name"]=discovery.selected.layer_name;
 result["cleanup"]=cleanup;return result;
}
FrameRun::FrameRun(Adb adb,fs::path helper,json target,uint64_t generation,std::string deployment,Callback callback,bool system_jank,bool early_prep_poll):system_jank_(system_jank),early_prep_enabled_(early_prep_poll){
 thread_=std::thread([this,base=std::move(adb),helper=std::move(helper),target=std::move(target),generation,deployment=std::move(deployment),cb=std::move(callback)]{
  auto adb=base.interruptible([this]{return stop_.expired(host_now_ns());});auto serial=target.at("serial").get<std::string>();
  const auto boot_id=target.value("boot_id",std::string()),hw_serial=target.value("hardware_serial",std::string());
  bool remote_touched=false,clean=false,trace_failed=false,selection_lost=false,pfcs_unreaped=false,pfcs_exit_missing=false,pfcs_unreaped_emitted=false;uint32_t pfcs_unreaped_count=0;std::string drain_error;
  std::unique_ptr<FrameTimelineStream>trace;FrameDelivery delivery(false);uint64_t boundary_reads=0;
  auto flush=[&](bool final){delivery.flush(host_now_ns(),stop_.cutoff.load(),final,[&](json&raw){if(trace)trace->annotate(raw);},[&](json raw){cb("frame_sample",std::move(raw));},[&](json revision){cb("frame_classification",std::move(revision));});};
  try{
   adb.check();if(!fs::is_regular_file(helper))throw Error("helper_missing","手机采集组件缺失，请修复安装");
   remote_touched=true;
   auto path=adb.deploy(serial,deployment,helper,boot_id);
   if(!stop_.abort){auto clock=clock_sample(adb,serial,path,boot_id);helper::SurfaceFlingerReference reference;FrameSelectionGuard selection_guard;FramePollContext context_state(adb,helper,target,generation,deployment);
    struct PfcsCloseSync {
     FramePollContext& ctx;bool& unreaped;uint32_t& count;bool& missing_exit;
     ~PfcsCloseSync(){
      (void)ctx.close_stream(200);
      if(ctx.pfcs_unreaped){unreaped=true;count=std::max(count,ctx.pfcs_unreaped_count);}
      if(ctx.pfcs_close_exit_missing)missing_exit=true;
     }
    } close_sync{context_state,pfcs_unreaped,pfcs_unreaped_count,pfcs_exit_missing};
    bool trace_attempted=false,candidates_emitted=false;
    int prep_early_remaining=early_prep_enabled_.load()?2:0;
    bool post_barrier_early_done=false;
    uint64_t next_clock_refresh=clock.received+30000000000ULL;
    while(!adb.cancelled()&&!stop_.expired(host_now_ns())){
     auto start=host_now_ns(),cutoff=stop_.cutoff.load(),before=delivery.through();if(cutoff&&delivery.closed(cutoff))break;
     if(selection_lost){context_state.pump_lease(adb);if(trace){trace->pump();flush(true);if(!trace->stop())trace_failed=true;trace.reset();}if(cutoff)break;std::this_thread::sleep_for(std::chrono::milliseconds(20));continue;}
     if(!system_jank_&&trace){trace->pump();flush(true);if(!trace->stop())trace_failed=true;trace.reset();}
     bool use_early_prep=false;
     uint64_t poll_end=start;
     FrameLayerObservation discovery;
     try{
      if(system_jank_&&!trace_attempted&&!cutoff){
       trace_attempted=true;
       try{trace=std::make_unique<FrameTimelineStream>(adb,target,deployment);delivery.enable_classification();}
       catch(const std::exception&e){cb("frame_classification_error",{{"message",e.what()}});}
      }
      if(trace)trace->pump();flush(false);
      if(!cutoff&&start>=next_clock_refresh){
       auto fresh=refresh_collection_clock(target.value("transport","")=="wifi",false,start-clock.received,[&](bool force){
        auto next=clock_sample(adb,serial,path,target.value("boot_id",""),force);if(frame_clock_discontinuity(clock.boot,clock.mono,next.boot,next.mono))reference.reset();clock=next;
       });
       if(!fresh)adb.cost("clock_refresh_delayed");
       next_clock_refresh=fresh?(clock.received+30000000000ULL):(host_now_ns()+5000000000ULL);
      }
      if(stop_.expired(host_now_ns()))break;
      if(stop_.cutoff.load())++boundary_reads;
      auto samples=poll(adb,target,generation,reference,clock,path,selection_guard,context_state,&stop_,!candidates_emitted?&discovery:nullptr);
      if(!candidates_emitted&&(!discovery.candidates.empty()||!discovery.selected.layer_name.empty())){
       candidates_emitted=true;
       json cands=json::array();for(const auto&cand:discovery.candidates)cands.push_back(layer_details(cand));
       cb("frame_candidates",{{"candidates",std::move(cands)},{"selection",layer_details(discovery.selected)},{"layer_name",discovery.selected.layer_name},{"layer_id",dec(discovery.selected.layer_id)},{"layer_adapter",discovery.selected.adapter},{"layer_fallback_reason",context_state.adapter.fallback_reason},{"owner_verified",discovery.selected.owner_verified},{"visible",discovery.selected.visible},{"reason",discovery.selected.reason}});
      }
      poll_end=host_now_ns();
      // After Poll #1 establishes an anchor during preparation, schedule an early
      // Poll #2 measured from poll_end (when Poll #1's latency read finished) with
      // >=125ms window so 30Hz/60Hz active rendering delivers >=3 valid intervals
      // (readying both fps and tool_jank together). If static (no_new_frame_live_window_unproven),
      // keep the anchor and fall back immediately to normal 500ms cadence.
      if(prep_early_remaining>0&&!samples.empty()){
       const auto& last=samples.back();
       const auto reason=last.value("reason",std::string());
       if(last.value("not_applicable",false)||reason=="no_new_frame_live_window_unproven"){
        prep_early_remaining=0;
       }else if(last.value("context_baseline",false)){
        --prep_early_remaining;use_early_prep=true;
       }else if(!measurement_started_ns_.load()&&!last.value("gap",false)&&last.contains("new_presented_ns")&&last["new_presented_ns"].size()<4){
        --prep_early_remaining;use_early_prep=true;
       }else{
        prep_early_remaining=0;
       }
      }
      // A stop arriving inside poll must never discard a successfully parsed batch.
      for(auto&raw:samples)delivery.accept(std::move(raw),host_now_ns());
      flush(false);
      }catch(const Error&e){
       context_state.full_at=0;if(!frame_transport_failure(e.code))reference.reset();
       drain_error=e.code;selection_lost=e.code=="selected_surface_lost";
       if(e.code=="pfcs_worker_unreaped"){pfcs_unreaped=true;pfcs_unreaped_count=std::max<uint32_t>(pfcs_unreaped_count,std::max<uint32_t>(1u,context_state.pfcs_unreaped_count));pfcs_unreaped_emitted=true;}
       auto& m=context_state.diagnostics.current().meta;auto cause=e.code=="frame_target"?m.value("cause",e.code):e.code;
       json cands=json::array();for(const auto&cand:discovery.candidates)cands.push_back(layer_details(cand));
       if(!cands.empty()||!discovery.selected.layer_name.empty()){
        cb("frame_candidates",{{"candidates",cands},{"selection",layer_details(discovery.selected)},{"layer_name",discovery.selected.layer_name},{"layer_id",dec(discovery.selected.layer_id)},{"layer_adapter",discovery.selected.adapter},{"layer_fallback_reason",context_state.adapter.fallback_reason},{"owner_verified",discovery.selected.owner_verified},{"visible",discovery.selected.visible},{"reason",discovery.selected.reason}});
       }
       cb("frame_error",{{"code",e.code},{"reason_code",cause},{"message",e.what()},{"candidates",std::move(cands)},{"selection",layer_details(discovery.selected)},{"diagnostic",context_state.diagnostics.failure(m.value("stage","capture"),cause)}});
      }
      catch(const std::exception&e){context_state.full_at=0;reference.reset();drain_error="frame_failed";cb("frame_error",{{"code",drain_error},{"message",e.what()}});}
     if(stop_.cutoff.load()){
      auto backoff=stop_.retry_at(host_now_ns(),before,delivery.through());
      while(!adb.cancelled()&&!stop_.expired(host_now_ns())&&host_now_ns()<backoff)std::this_thread::sleep_for(std::chrono::milliseconds(5));
     }
     const uint64_t prep_iv=std::max<uint64_t>(frame_early_poll_interval_ns(context_state.refresh_ns),125000000ULL);
     auto next=use_early_prep?(poll_end+prep_iv):frame_poll_deadline(start,context_state.refresh_ns);
     bool post_barrier_armed=false;
     while(!adb.cancelled()&&!stop_.expired(host_now_ns())&&host_now_ns()<next){
      if(selection_lost)break;
      if(!post_barrier_early_done&&!post_barrier_armed){
       const uint64_t mstart=measurement_started_ns_.load();
       if(mstart){
        const uint64_t early_iv=frame_early_poll_interval_ns(context_state.refresh_ns);
        const uint64_t early_at=std::max(poll_end+early_iv,mstart+early_iv);
        if(early_at<next)next=early_at;
        post_barrier_armed=true;
       }
      }
      if(trace)trace->pump();flush(false);
      context_state.pump_lease(adb);
      if(stop_.cutoff.load())break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
     }
     if(post_barrier_armed)post_barrier_early_done=true;
    }
   }
  }catch(const Error&e){drain_error=e.code;if(e.code=="pfcs_worker_unreaped"){pfcs_unreaped=true;pfcs_unreaped_count=std::max<uint32_t>(1u,pfcs_unreaped_count);pfcs_unreaped_emitted=true;}cb("frame_error",{{"code",e.code},{"message",e.what()}});}
   catch(const std::exception&e){drain_error="frame_failed";cb("frame_error",{{"code",drain_error},{"message",e.what()}});}
  if(pfcs_unreaped&&!pfcs_unreaped_emitted){
   drain_error="pfcs_worker_unreaped";
   cb("frame_error",{{"code","pfcs_worker_unreaped"},{"message","设备端帧采集子进程组在停止时未能完全收净"}});
  }
  // The classification deadline advances independently of successful frame polls.
  // Flush remaining classification revisions before the producer acknowledges stop.
  while(trace&&!delivery.empty()&&!adb.cancelled()&&!stop_.expired(host_now_ns())){trace->pump();flush(false);if(!delivery.empty())std::this_thread::sleep_for(std::chrono::milliseconds(10));}
  flush(true);
  auto receipt=delivery.receipt(stop_.cutoff.load(),host_now_ns());receipt["boundary_reads"]=boundary_reads;receipt["error"]=drain_error;receipt["timed_out"]=stop_.cutoff.load()&&!delivery.closed(stop_.cutoff.load())&&stop_.expired(host_now_ns());
  if(!remote_touched){
   receipt["cleanup"]="not_required";
  }else{
   bool trace_clean=!trace_failed;
   if(trace&&!trace->stop())trace_clean=false;
   if(trace_clean){try{clean=adb.cleanup_scope().cleanup_if_inactive(serial,deployment,system_jank_,boot_id,hw_serial);}catch(...){clean=false;}}
   if(pfcs_unreaped){
    receipt["unreaped_descendants"]=pfcs_unreaped_count;
    clean=false;
   }
   if(pfcs_exit_missing){
    receipt["pfcs_exit_missing"]=true;
    clean=false;
   }
   receipt["cleanup"]=clean?"confirmed":"unconfirmed";
  }
  cb("frame_finished",std::move(receipt));
 });
}
FrameRun::~FrameRun(){stop();if(thread_.joinable())thread_.join();}
}
