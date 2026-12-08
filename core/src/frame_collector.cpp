#include "perfcat/frame_collector.hpp"
#include "perfcat/helper_client.hpp"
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
ClockMap clock_sample(const Adb&adb,const std::string&serial,const std::string&path,bool force=false){
 auto value=helper_clock_map(serial,path,&adb,force);ClockMap map;map.requested=number(value,"host_request_ns");map.received=number(value,"host_response_ns");map.mono=number(value,"device_mono_ns");map.boot=number(value,"device_boot_ns");map.lower=std::stoll(value.at("offset_lower_ns").get<std::string>());map.upper=std::stoll(value.at("offset_upper_ns").get<std::string>());return map;
}
std::string shell_quote(const std::string&value){std::string result="'";for(char c:value){if(c=='\'')result+="'\\''";else result+=c;}return result+"'";}
std::string frame_query(const Adb&adb,const std::string&serial,const std::string&script,uint32_t timeout_ms,const FrameStop*stop=nullptr,size_t limit=4*1024*1024){
 adb.check();adb.cost("requests");auto deadline=host_now_ns()+uint64_t(timeout_ms)*1000000ULL;
 // The same authenticated local ADB server transport as the resource helper.
 // AdbStream quotes each argv item; pass the shell script without extra quotes.
 // Use the query budget for the handshake too. The former 500ms cap aborted
 // recoverable Wi-Fi delays before the 1.5/3s query deadline was reached.
 AdbStream stream(serial,{"sh","-c",script},timeout_ms,[&]{
  if(stop&&stop->expired(host_now_ns()))throw Error("frame_stop_timeout","停止排空达到时限，未闭合尾段保留为未知");
  return adb.cancelled()||host_now_ns()>=deadline;
 });std::string output;std::vector<uint8_t>bytes;
 while(host_now_ns()<deadline){
  adb.check();if(stop&&stop->expired(host_now_ns())){stream.terminate();throw Error("frame_stop_timeout","停止排空达到时限，未闭合尾段保留为未知");}
  if(stream.read(bytes,10)){if(output.size()+bytes.size()>limit)throw Error("frame_query_limit","帧来源输出超过单次读取上限");output.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());}
  else if(stream.exited()){if(!stream.error_text().empty())throw Error("frame_query",stream.error_text());adb.cost("response_bytes",output.size());return output;}
 }
 stream.terminate();throw Error("frame_query_timeout","帧来源查询超时，连续性窗口已关闭");
}
struct FramePollContext {
 FrameDiagnostics diagnostics;
 bool inactive=false;
 uint64_t full_at=0,refresh_ns=0;
 FrameAdapterPreference adapter;
 helper::LayerEvidence previous;
 bool enabled=std::getenv("PERFCAT_FRAME_FULL_CONTEXT")==nullptr;
 bool native=std::getenv("PERFCAT_FRAME_LEGACY_CONTEXT")==nullptr;
 FramePollContext(const Adb& adb,const fs::path& helper,const json& target,uint64_t generation,const std::string& operation)
  :diagnostics(adb.frame_diagnostics(),helper,target,generation,operation){diagnostics.begin(host_now_ns());}
};
std::vector<json> poll(const Adb&adb,const json&t,uint64_t generation,helper::SurfaceFlingerReference&reference,ClockMap&clock,const std::string&path,FrameSelectionGuard&selection_guard,FramePollContext&state,const FrameStop*stop=nullptr,FrameLayerObservation*discovery=nullptr,uint64_t deadline=0){
 auto begin=host_now_ns();if(!deadline)deadline=begin+3000000000ULL;
 auto& batch=state.diagnostics.begin(begin);
 if(discovery)*discovery={};
 const auto remaining=[&](uint32_t cap){adb.check();auto now=host_now_ns();if(now>=deadline)throw Error("frame_query_timeout","本批读取已达到总时限");return static_cast<uint32_t>(std::min<uint64_t>(cap,(deadline-now+999999)/1000000));};
 selection_guard.verify(t,{}); // A persisted loss/process rebind precedes applicability checks.
 auto serial=t.at("serial").get<std::string>();
  // One bounded helper query captures fresh raw context, with at most three
  // independent commands running together. Every identity/visibility proof is
  // still interpreted here; previous context only chooses full versus fast mode.
 const bool proto=!state.inactive&&begin>=state.adapter.retry_at;
 const bool fast=!discovery&&!proto&&state.enabled&&state.full_at&&begin-state.full_at<2000000000ULL&&state.previous.owner_evidence=="direct_layer_pid_uid"&&state.previous.adapter=="sf_flat_tree_v1";
 const bool speculative_latency=!state.inactive&&state.enabled&&!state.previous.layer_name.empty();
 const auto token="PERFCAT_"+unique_id();std::vector<std::pair<std::string,std::string>>commands={
  {"clock_before",path+" --clock-text"},{"activity","dumpsys activity activities"},{"power","dumpsys power"},
  {"process","cat /proc/"+dec(number(t,"pid"))+"/stat 2>&1"}};
 if(!state.inactive&&!fast)commands.push_back({"layers","dumpsys SurfaceFlinger --list"});
 if(!state.inactive&&!proto)commands.push_back({"metadata","dumpsys SurfaceFlinger"});
 if(!state.inactive&&!fast&&!proto)commands.push_back({"windows","dumpsys window windows"});
 if(speculative_latency)commands.push_back({"latency","dumpsys SurfaceFlinger --latency "+shell_quote(state.previous.layer_name)});
 commands.push_back({"clock_after",path+" --clock-text"});
 adb.cost(state.inactive?"frame_conditions_only_queries":proto?"frame_proto_context_queries":fast?"frame_fast_context_queries":"frame_full_context_queries");adb.cost("device_source_reads",commands.size());
 std::string script;std::vector<std::string>names;for(const auto&[name,command]:commands){names.push_back(name);script+="echo "+token+":"+name+"; "+command+"; perfcat_status=$?; echo; echo "+token+":end:"+name+":$perfcat_status; ";}
 std::string context_raw;unsigned context_requests=0,parallelism=1;std::string context_backend="legacy_shell_batch";
 const auto query_context=[&](const std::string&command){++context_requests;auto raw=frame_query(adb,serial,command,remaining(3000),stop);raw.erase(std::remove(raw.begin(),raw.end(),'\r'),raw.end());return raw;};
 if(state.native){
  const auto session=fs::path(path).parent_path().filename().string();
  auto command="exec "+shell_quote(path)+" --frame-context --session "+shell_quote(session)+" --token "+shell_quote(token)+" --pid "+dec(number(t,"pid"))+" --mode "+(state.inactive?"conditions":proto?"inventory":fast?"fast":"full");
  if(speculative_latency)command+=" --latency-layer "+shell_quote(state.previous.layer_name);
  context_raw=query_context(command);
  if(auto cost=native_frame_context_cost(context_raw,token)){
   if(cost->commands!=commands.size()-3)throw Error("frame_context","设备帧状态批次命令数量不符");
   parallelism=cost->parallelism;context_backend="native_bounded_v1";adb.cost("frame_native_context_queries");adb.cost("frame_native_commands",cost->commands);
  }else{state.native=false;adb.cost("frame_legacy_helper_fallbacks");context_raw=query_context(script);}
 }else context_raw=query_context(script);
 auto& context=batch.inputs;context=frame_context_sections(context_raw,token,names);
 batch.meta["read_order"]=names;
 if(speculative_latency)batch.meta["speculative_layer"]=layer_details(state.previous);
 auto context_end=host_now_ns();
 auto validate_clock=[&](const std::string&text){std::istringstream input(text);uint64_t boot{},mono{};if(!(input>>boot>>mono))throw Error("clock_unavailable","本次帧查询缺少设备时钟证据");json previous={{"device_boot_ns",dec(clock.boot)},{"device_mono_ns",dec(clock.mono)}};
  if(frame_clock_discontinuity(clock.boot,clock.mono,boot,mono)){reference.reset();clock=clock_sample(adb,serial,path,true);throw Error("clock_rebased","检测到设备休眠；已重建时钟映射和帧连续性基线");}
 };
 validate_clock(context["clock_before"]);validate_clock(context["clock_after"]);
 auto conditions=frame_context_conditions(context,t,begin);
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
   request("sf_proto","SurfaceFlinger --proto");request("wm_proto","window --proto");
   if(state.previous.owner_evidence=="surface_proto_parent_and_wm_text_session")request("windows","window windows");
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
  else if(state.native){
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
 context["latency"]=std::move(latency);batch.meta["end_ns"]=dec(end);batch.meta["conditions_verified"]=conditions_verified;batch.meta["conditions"]=conditions;
 auto result=reference.accept(frame_target,evidence,context.at("latency"),begin,end,conditions_verified);
 batch.meta["stage"]="continuity";batch.meta["cause"]=result.reason;
 json raw={{"layer_name",evidence.layer_name},{"layer_id",dec(evidence.layer_id)},{"layer_adapter",evidence.adapter},{"layer_owner_evidence",evidence.owner_evidence},{"layer_selection_mode",selected_frame_layer(t).empty()?"automatic":"manual"},{"read_start_host_ns",dec(begin)},{"read_end_host_ns",dec(end)},{"source",source},{"time_domain","device_monotonic"},{"condition_evidence",conditions},
   {"query_timing",{{"context_ns",dec(context_end-begin)},{"latency_and_parse_ns",dec(end-context_end)},{"adb_round_trips",context_requests+(batched?0:1)},{"context_mode",fast?"fresh_sf_direct_owner":batch.meta.at("mode").get<std::string>()},{"context_backend",context_backend},{"device_command_parallelism",parallelism},{"transport","adb_smart_socket_exec"}}},
  {"clock_mapping",{{"host_request_ns",dec(clock.requested)},{"host_response_ns",dec(clock.received)},{"device_mono_ns",dec(clock.mono)},{"device_boot_ns",dec(clock.boot)},{"offset_lower_ns",std::to_string(clock.lower)},{"offset_upper_ns",std::to_string(clock.upper)},{"clock_resolution_allowance_ns","16000000"}}}};
 state.refresh_ns=result.refresh_ns;
 auto clock_pair=[&](const char* key){std::istringstream in(context.at(key));uint64_t boot=0,mono=0;in>>boot>>mono;return std::pair{boot,mono};};
 auto [boot_before,mono_before]=clock_pair(context.contains("latency_clock_before")?"latency_clock_before":"clock_before");
 auto [boot_after,mono_after]=clock_pair(context.contains("latency_clock_after")?"latency_clock_after":"clock_after");
 raw["batch_clock_bounds"]={{"boot_before",dec(boot_before)},{"mono_before",dec(mono_before)},{"boot_after",dec(boot_after)},{"mono_after",dec(mono_after)}};
 batch.meta["invalid_row_values"]=raw["invalid_row_values"]={{"zero_rows",result.zero_rows},{"pending_max_rows",result.pending_max_rows},{"duplicate_rows",result.duplicate_rows}};
 raw["layer_fallback_reason"]=state.adapter.fallback_reason;
 size_t payload=0;for(auto& [key,bytes]:context)if(!key.ends_with(":error"))payload+=bytes.size();
 raw["query_timing"]["input_bytes"]=payload;raw["query_timing"]["context_batch_bytes"]=context_raw.size();
 if(stop&&(result.gap||result.reason=="no_new_frame_live_window_unproven")&&!result.context_baseline)raw["frame_diagnostics"]=state.diagnostics.failure("continuity",result.reason);
 return frame_poll_samples(result,raw);
}
}
std::string frame_probe_failure_reason(const std::string&reason,uint64_t query_ns){
 std::string message=reason=="baseline_required"?"帧源基线刚建立或发生重置，尚未取得连续帧区间":reason=="no_new_frame_live_window_unproven"?"未取得新呈现及健康空窗口证据，不能认定零FPS":reason=="overlap_anchor_missing"?"帧历史缺少上批锚点，且未取得可独立验证的区间":reason=="invalid_rows_between_presentations"?"呈现记录之间存在无效行，连续性已分段":reason;
 return message+" ["+reason+"]; second_query_ms="+std::to_string(query_ns/1000000ULL);
}
static json probe_frames_impl(const Adb&adb,const fs::path&helper,const json&t,uint64_t generation,bool system_jank,const std::string&deployment,std::string&cleanup,FrameLayerObservation&discovery,FramePollContext&context_state,const std::function<void(json)>&basic_ready){
 auto serial=t.at("serial").get<std::string>();auto path=adb.deploy(serial,deployment,helper,t.value("boot_id",""));cleanup="unconfirmed";
 try{
  auto clock=clock_sample(adb,serial,path);helper::SurfaceFlingerReference reference;FrameSelectionGuard selection_guard;auto start=host_now_ns();auto first=poll(adb,t,generation,reference,clock,path,selection_guard,context_state,nullptr,&discovery);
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
  }catch(const std::exception&e){jank["reason"]=std::string("FrameTimeline 探测失败：")+e.what();}
  if(system_jank&&!cleanup_frametimeline(adb.cleanup_scope(),serial,deployment))throw Error("frametimeline_cleanup","FrameTimeline 探测清理未确认");
  adb.cleanup_scope().cleanup(serial,deployment);cleanup="confirmed";
  return {{"available",true},{"source",second["source"]},{"layer_name",second["layer_name"]},{"evidence",second},{"system_jank",jank},{"reason","当前手机只读探测通过；图形API、准确性与扰动尚待正式验收"}};
 }catch(...){try{if(!system_jank||cleanup_frametimeline(adb.cleanup_scope(),serial,deployment)){adb.cleanup_scope().cleanup(serial,deployment);cleanup="confirmed";}}catch(...){}throw;}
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
FrameRun::FrameRun(Adb adb,fs::path helper,json target,uint64_t generation,std::string deployment,Callback callback,bool system_jank):system_jank_(system_jank){
 thread_=std::thread([this,base=std::move(adb),helper=std::move(helper),target=std::move(target),generation,deployment=std::move(deployment),cb=std::move(callback)]{
  auto adb=base.interruptible([this]{return stop_.expired(host_now_ns());});auto serial=target.at("serial").get<std::string>();bool deployed=false,clean=true,selection_lost=false;std::string drain_error;
  std::unique_ptr<FrameTimelineStream>trace;FrameDelivery delivery(false);uint64_t boundary_reads=0;
  auto flush=[&](bool final){delivery.flush(host_now_ns(),stop_.cutoff.load(),final,[&](json&raw){if(trace)trace->annotate(raw);},[&](json raw){cb("frame_sample",std::move(raw));},[&](json revision){cb("frame_classification",std::move(revision));});};
  try{
   auto path=adb.deploy(serial,deployment,helper,target.value("boot_id",""));deployed=true;
   if(!stop_.abort){auto clock=clock_sample(adb,serial,path);helper::SurfaceFlingerReference reference;FrameSelectionGuard selection_guard;FramePollContext context_state(adb,helper,target,generation,deployment);
    bool trace_attempted=false;uint64_t next_clock_refresh=clock.received+30000000000ULL;
    while(!adb.cancelled()&&!stop_.expired(host_now_ns())){
     auto start=host_now_ns(),cutoff=stop_.cutoff.load(),before=delivery.through();if(cutoff&&delivery.closed(cutoff))break;
     if(selection_lost){if(trace){trace->pump();flush(true);if(!trace->stop())clean=false;trace.reset();}if(cutoff)break;std::this_thread::sleep_for(std::chrono::milliseconds(20));continue;}
     try{
      if(system_jank_&&!trace_attempted&&!cutoff){
       trace_attempted=true;
       try{trace=std::make_unique<FrameTimelineStream>(adb,target,deployment);delivery.enable_classification();}
       catch(const std::exception&e){cb("frame_classification_error",{{"message",e.what()}});}
      }
      if(trace)trace->pump();flush(false);
      if(!cutoff&&start>=next_clock_refresh){
       auto fresh=refresh_collection_clock(target.value("transport","")=="wifi",false,start-clock.received,[&](bool force){
        auto next=clock_sample(adb,serial,path,force);if(frame_clock_discontinuity(clock.boot,clock.mono,next.boot,next.mono))reference.reset();clock=next;
       });
       if(!fresh)adb.cost("clock_refresh_delayed");
       next_clock_refresh=host_now_ns()+(fresh?30000000000ULL:5000000000ULL);
      }
      if(stop_.expired(host_now_ns()))break;
      if(stop_.cutoff.load())++boundary_reads;
      auto samples=poll(adb,target,generation,reference,clock,path,selection_guard,context_state,&stop_);
      // A stop arriving inside poll must never discard a successfully parsed batch.
      for(auto&raw:samples)delivery.accept(std::move(raw),host_now_ns());
      flush(false);
      }catch(const Error&e){context_state.full_at=0;if(!frame_transport_failure(e.code))reference.reset();drain_error=e.code;selection_lost=e.code=="selected_surface_lost";auto& m=context_state.diagnostics.current().meta;auto cause=e.code=="frame_target"?m.value("cause",e.code):e.code;cb("frame_error",{{"code",e.code},{"message",e.what()},{"diagnostic",context_state.diagnostics.failure(m.value("stage","capture"),cause)}});}
      catch(const std::exception&e){context_state.full_at=0;reference.reset();drain_error="frame_failed";cb("frame_error",{{"code",drain_error},{"message",e.what()}});}
     if(stop_.cutoff.load()){
      auto backoff=stop_.retry_at(host_now_ns(),before,delivery.through());
      while(!adb.cancelled()&&!stop_.expired(host_now_ns())&&host_now_ns()<backoff)std::this_thread::sleep_for(std::chrono::milliseconds(5));
     }
     auto next=frame_poll_deadline(start,context_state.refresh_ns);
     while(!adb.cancelled()&&!stop_.expired(host_now_ns())&&host_now_ns()<next){if(selection_lost)break;if(trace)trace->pump();flush(false);if(stop_.cutoff.load())break;std::this_thread::sleep_for(std::chrono::milliseconds(10));}
    }
   }
  }catch(const Error&e){drain_error=e.code;cb("frame_error",{{"code",e.code},{"message",e.what()}});}
   catch(const std::exception&e){drain_error="frame_failed";cb("frame_error",{{"code",drain_error},{"message",e.what()}});}
  // The classification deadline advances independently of successful frame polls.
  // Flush remaining classification revisions before the producer acknowledges stop.
  while(trace&&!delivery.empty()&&!adb.cancelled()&&!stop_.expired(host_now_ns())){trace->pump();flush(false);if(!delivery.empty())std::this_thread::sleep_for(std::chrono::milliseconds(10));}
  flush(true);
  auto receipt=delivery.receipt(stop_.cutoff.load(),host_now_ns());receipt["boundary_reads"]=boundary_reads;receipt["error"]=drain_error;receipt["timed_out"]=stop_.cutoff.load()&&!delivery.closed(stop_.cutoff.load())&&stop_.expired(host_now_ns());
  if(trace&&!trace->stop())clean=false;
  if(deployed&&clean)try{adb.cleanup_scope().cleanup(serial,deployment);}catch(...){clean=false;}
  receipt["cleanup"]=clean?"confirmed":"unconfirmed";cb("frame_finished",std::move(receipt));
 });
}
FrameRun::~FrameRun(){stop();if(thread_.joinable())thread_.join();}
}
