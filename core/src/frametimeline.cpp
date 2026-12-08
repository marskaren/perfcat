#include "perfcat/frametimeline.hpp"
#include "proto_fields.hpp"
#include "perfcat/helper.hpp"
#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <sstream>

namespace perfcat {
namespace {
constexpr size_t packet_limit=2*1024*1024;
using namespace proto_wire;
std::string quote(const std::string&s){std::string r="'";for(char c:s)r+=c=='\''?"'\\''":std::string(1,c);return r+"'";}
std::string normalized_layer(std::string s){if(s.starts_with("TX - "))s.erase(0,5);return s;}
json unknown(const std::string&reason){return {{"jank",nullptr},{"source",frametimeline_source},{"reason",reason}};}
// Matches Perfetto's Self Jank / Other Jank categories. Stuffing alone is a
// latency state, not a deadline jank. Unspecified/future bits are not non-jank.
json classification(uint64_t mask){if(!mask||(mask&~2047ULL)||(mask&1024)||((mask&1)&&mask!=1))return nullptr;return bool(mask&382ULL);}
void validate_deployment(const std::string&value){if(value.empty()||value.size()>160||value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos)throw Error("frametimeline_identity","Invalid FrameTimeline deployment identity");}
// Wire IDs pinned to Perfetto v59.1 TraceConfig/DataSourceConfig. Binary
// configuration avoids the CLI's explicitly unstable --txt parser interface.
std::string trace_config_shell(){
 auto var=[](uint64_t value){std::string out;do{out+=static_cast<char>((value&127)|(value>127?128:0));value>>=7;}while(value);return out;};
 auto num=[&](unsigned id,uint64_t value){return var(uint64_t(id)<<3)+var(value);};
 auto blob=[&](unsigned id,const std::string&value){return var((uint64_t(id)<<3)|2)+var(value.size())+value;};
 auto config=blob(1,num(1,2048)+num(4,1))+blob(2,blob(1,blob(1,"android.surfaceflinger.frametimeline")))+num(3,60000)+num(8,1)+num(9,250)+num(10,8388608)+num(13,250)+num(36,1);
 std::string escaped;for(unsigned char byte:config){escaped+="\\0";escaped+=static_cast<char>('0'+((byte>>6)&7));escaped+=static_cast<char>('0'+((byte>>3)&7));escaped+=static_cast<char>('0'+(byte&7));}return escaped;
}
}
struct FrameTimelineDecoder::Impl {
 struct Start {uint64_t token{},display{},pid{},begin{},end{},clock{},mask{},present{},buffer{},sequence{};unsigned kind{};bool has_mask=false,has_buffer=false;std::string layer;};
 uint64_t pid,packets=0,frame_packets=0,display_count=0,target_count=0,losses=0,initial_loss_flags=0,skipped_incremental=0;std::string error;
 struct Sequence {bool incremental_valid=false;};
 std::vector<uint8_t>buffer;std::map<uint64_t,Sequence>sequences;std::map<uint64_t,uint64_t>default_clocks;
 std::map<std::pair<uint64_t,uint64_t>,Start>open;
 std::map<uint64_t,Start>displays;std::deque<Start>surfaces;
 explicit Impl(uint64_t p):pid(p){}
 void packet(std::span<const uint8_t>b){
  auto f=fields(b);auto seq=integer(f,10);auto event=find(f,76);++packets;
  // Packet state applies even when no FrameTimelineEvent is present. An initial
  // loss flag is a capture boundary; subsequent flags taint this entire capture.
  if(!seq){if(event)throw Error("frametimeline_sequence","Missing FrameTimeline packet sequence");return;}
  bool seen=sequences.contains(seq);auto&state=sequences[seq];
  if(sequences.size()>1024)throw Error("frametimeline_limit","Too many packet sequences");
  if(integer(f,42)){
   if(seen)++losses;else ++initial_loss_flags;
   state.incremental_valid=false;default_clocks.erase(seq);
   if(seen){open.clear();displays.clear();surfaces.clear();}
  }
  auto flags=integer(f,13);
  if((flags&1)||integer(f,41)){
   state.incremental_valid=true;default_clocks.erase(seq);
   std::erase_if(open,[&](const auto&entry){return entry.first.first==seq;});
   std::erase_if(displays,[&](const auto&entry){return entry.second.sequence==seq;});
   std::erase_if(surfaces,[&](const auto&entry){return entry.sequence==seq;});
  }
  if((flags&2)&&!state.incremental_valid){++skipped_incremental;return;}
  if(auto defaults=find(f,59)){if(defaults->wire!=2)throw Error("frametimeline_proto","Invalid packet defaults");default_clocks[seq]=integer(fields(defaults->bytes),58,6);}
  if(!event)return;++frame_packets;
  auto timestamp=integer(f,8),clock=integer(f,58,default_clocks.contains(seq)?default_clocks[seq]:6);if(!timestamp||timestamp>INT64_MAX||!(clock==3||clock==6))throw Error("frametimeline_clock","FrameTimeline timestamp/clock unsupported");
  if(event->wire!=2)throw Error("frametimeline_proto","Invalid FrameTimelineEvent");auto events=fields(event->bytes);if(events.size()!=1)throw Error("frametimeline_proto","Ambiguous FrameTimeline event");auto e=events.front();if(e.wire!=2)throw Error("frametimeline_proto","Invalid FrameTimeline event body");if(e.id!=2&&e.id!=4&&e.id!=5)return;auto v=fields(e.bytes);auto cookie=integer(v,1);if(!cookie)throw Error("frametimeline_proto","Missing frame cookie");auto key=std::make_pair(seq,cookie);
  if(e.id==5){auto it=open.find(key);if(it==open.end())return;auto s=it->second;open.erase(it);if(clock!=s.clock||timestamp<s.begin)throw Error("frametimeline_clock","Invalid frame end");s.end=timestamp;if(s.kind==2){display_count++;displays[s.token]=s;while(displays.size()>2048)displays.erase(displays.begin());}else{surfaces.push_back(std::move(s));while(surfaces.size()>2048)surfaces.pop_front();}return;}
  Start s;s.sequence=seq;s.kind=e.id;s.token=integer(v,2);s.pid=integer(v,e.id==4?4:3);s.begin=timestamp;s.clock=clock;
  if(!s.token||s.token>INT64_MAX||!s.pid)throw Error("frametimeline_proto","Invalid frame identity");
  if(e.id==4){if(s.pid!=pid)return;target_count++;s.display=integer(v,3);s.layer=string_field(v,5);s.mask=integer(v,9);s.has_mask=find(v,9)!=nullptr;s.present=integer(v,6);s.buffer=integer(v,11);s.has_buffer=find(v,11)!=nullptr;}
  else{s.present=integer(v,4);s.mask=integer(v,7);}
  if(open.contains(key))throw Error("frametimeline_proto","Duplicate live frame cookie");open[key]=std::move(s);if(open.size()>8192)throw Error("frametimeline_limit","Unclosed FrameTimeline events exceed limit");
 }
};
FrameTimelineDecoder::FrameTimelineDecoder(uint64_t pid):impl_(std::make_unique<Impl>(pid)){}
FrameTimelineDecoder::~FrameTimelineDecoder()=default;
void FrameTimelineDecoder::feed(std::span<const uint8_t>bytes){auto&p=*impl_;if(!p.error.empty())return;try{if(bytes.size()>packet_limit||p.buffer.size()+bytes.size()>2*packet_limit)throw Error("frametimeline_limit","Perfetto input exceeds bounded buffer");p.buffer.insert(p.buffer.end(),bytes.begin(),bytes.end());size_t used=0;
 while(used<p.buffer.size()){auto b=std::span<const uint8_t>(p.buffer);size_t pos=used;uint64_t tag=0,length=0;if(!varint(b,pos,tag))break;if(tag!=10)throw Error("frametimeline_proto","Invalid Trace packet envelope");if(!varint(b,pos,length))break;if(length>packet_limit)throw Error("frametimeline_limit","Perfetto packet too large");if(length>b.size()-pos)break;p.packet(b.subspan(pos,static_cast<size_t>(length)));used=pos+static_cast<size_t>(length);}if(used)p.buffer.erase(p.buffer.begin(),p.buffer.begin()+used);
 }catch(const std::exception&e){p.error=e.what();p.open.clear();p.displays.clear();p.surfaces.clear();p.buffer.clear();}}
json FrameTimelineDecoder::diagnostics()const{auto&p=*impl_;return {{"packets",p.packets},{"frame_packets",p.frame_packets},{"display_frames",p.display_count},{"target_surface_frames",p.target_count},{"packet_losses",p.losses},{"packet_loss_semantics","observed_noninitial_loss_flags"},{"initial_loss_flags",p.initial_loss_flags},{"skipped_incremental_packets",p.skipped_incremental},{"error",p.error},{"buffer_bytes",p.buffer.size()}};}
json FrameTimelineDecoder::match(uint64_t mono,int64_t boot_minus_mono,const std::string&layer)const{auto&p=*impl_;if(!p.error.empty())return unknown(p.error);if(p.losses)return unknown("FrameTimeline 数据包丢失，本段分类不可用");json result=unknown("尚无可与目标呈现帧关联的系统分类");size_t matches=0;
 for(auto&s:p.surfaces){if(normalized_layer(s.layer)!=normalized_layer(layer)||!s.has_buffer||s.buffer!=1||s.present<1||s.present>3)continue;auto d=p.displays.find(s.display);if(d==p.displays.end()||d->second.present<1||d->second.present>3)continue;const auto&display=d->second;int64_t presented=static_cast<int64_t>(display.end);if(display.clock==6){if(presented<boot_minus_mono||(boot_minus_mono<0&&presented>INT64_MAX+boot_minus_mono))continue;presented-=boot_minus_mono;}if(mono>INT64_MAX)continue;auto delta=presented-static_cast<int64_t>(mono);if(delta < -1000000||delta > 1000000)continue;
  if(++matches>1)return unknown("多个系统帧与同一目标呈现匹配，关联不唯一");result={{"jank",s.has_mask?classification(s.mask):json(nullptr)},{"source",frametimeline_source},{"reason",s.has_mask&&!classification(s.mask).is_null()?"":"系统分类缺失、未指定或包含未知标记"},{"surface_frame_token",dec(s.token)},{"display_frame_token",dec(s.display)},{"pid",dec(s.pid)},{"surface_sequence",dec(s.sequence)},{"display_sequence",dec(display.sequence)},{"layer_name",s.layer},{"jank_type",s.has_mask?json(s.mask):json(nullptr)},{"present_type",s.present},{"is_buffer",s.buffer==1},{"surface_start_ns",dec(s.begin)},{"surface_end_ns",dec(s.end)},{"display_present_ns",dec(display.end)},{"timestamp_clock_id",display.clock},{"surface_clock_id",s.clock},{"match_delta_ns",std::to_string(delta)},{"matching_policy","verified_layer_unique_present_within_1ms_v1"},{"classification_policy","perfetto_self_or_other_jank_v1"}};
 }return result;
}

void FrameTimelineJoin::enforce(json&annotations){
 std::map<Token,std::vector<std::string>>matches;
 for(auto it=annotations.begin();it!=annotations.end();++it)if(it.value()["jank"].is_boolean())matches[{it.value().at("surface_frame_token").get<std::string>(),it.value().at("display_frame_token").get<std::string>()}].push_back(it.key());
 for(auto&[token,times]:matches){bool ambiguous=times.size()!=1||(claimed_.contains(token)&&claimed_[token]!=times.front());if(ambiguous){for(auto&time:times){annotations[time]["jank"]=nullptr;annotations[time]["reason"]="同一系统帧关联到多个目标呈现时间，分类未知";}if(!claimed_.contains(token))order_.push_back(token);claimed_[token]="";}else if(!claimed_.contains(token)){claimed_[token]=times.front();order_.push_back(token);}}
 while(order_.size()>4096){claimed_.erase(order_.front());order_.pop_front();}
}
struct FrameTimelineStream::Impl {
 struct Capture {std::unique_ptr<AdbStream>stream,reader;std::unique_ptr<FrameTimelineDecoder>decoder;uint64_t began{},read_at{},offset{};std::string slot,file;};
 Adb adb;json target;std::string deployment,dir,server_host;uint16_t server_port=5037;std::deque<Capture>captures;FrameTimelineJoin join;bool stopped=false,cleaned=false;std::string error;uint64_t next_slot=0,retired=0,retired_displays=0,retired_targets=0,retired_losses=0;std::string retired_error;
 Impl(Adb a,json t,std::string d,uint16_t port):adb(std::move(a)),target(std::move(t)),deployment(std::move(d)),dir("/data/local/tmp/perfcat/v1/"+deployment),server_host(adb.stream_host()),server_port(port?port:adb.stream_port()){validate_deployment(deployment);}
 void start(){auto slot="ft_"+dec(next_slot++);auto stem=dir+"/"+slot;auto file="/data/misc/perfetto-traces/perfcat_ft_"+deployment+"_"+slot+".pftrace";
  // Each child has a 60s system-enforced duration and an 8MiB file limit. Overlap rotations;
  // timestamp/token matching deduplicates their shared events. No global stop.
  auto child="cat /proc/$$/stat > "+stem+".stat; exec perfetto -c - -o "+file+" 2>"+stem+".err";
  auto script="printf '%b' "+quote(trace_config_shell())+" | sh -c "+quote(child);
  Capture c;c.began=host_now_ns();c.slot=slot;c.file=file;c.decoder=std::make_unique<FrameTimelineDecoder>(number(target,"pid"));adb.check();adb.cost("frametimeline_starts");adb.cost("requests");adb.cost("adb_smart_socket_requests");c.stream=std::make_unique<AdbStream>(target.at("serial"),std::vector<std::string>{"sh","-c",script},2000,[this]{return adb.cancelled();},server_port,server_host);captures.push_back(std::move(c));
 }
};
FrameTimelineStream::FrameTimelineStream(Adb adb,json t,std::string d,uint16_t server_port):impl_(std::make_unique<Impl>(std::move(adb),std::move(t),std::move(d),server_port)){impl_->start();}
FrameTimelineStream::~FrameTimelineStream(){try{stop();}catch(...){}}
void FrameTimelineStream::pump(){auto&p=*impl_;if(p.stopped||!p.error.empty())return;try{if(!p.captures.empty()&&host_now_ns()-p.captures.back().began>=45000000000ULL){if(p.captures.size()>=3)throw Error("frametimeline_limit","FrameTimeline 旧会话未按时结束");p.start();}
 for(auto&c:p.captures){std::vector<uint8_t>b;while(c.stream->read(b,0)){};
  if(!c.reader&&host_now_ns()-c.read_at>=250000000ULL){c.read_at=host_now_ns();auto script="if [ -f "+c.file+" ]; then tail -c +"+dec(c.offset+1)+" "+c.file+" 2>/dev/null; fi";p.adb.check();p.adb.cost("requests");p.adb.cost("adb_smart_socket_requests");c.reader=std::make_unique<AdbStream>(p.target.at("serial"),std::vector<std::string>{"sh","-c",script},1000,[&p]{return p.adb.cancelled();},p.server_port,p.server_host);}
  size_t total=0;if(c.reader){while(c.reader->read(b,0)){c.offset+=b.size();c.decoder->feed(b);total+=b.size();if(total>4*1024*1024||c.offset>9*1024*1024)throw Error("frametimeline_limit","FrameTimeline drain exceeded budget");}if(c.reader->exited())c.reader.reset();}
  if(c.stream->exited()&&host_now_ns()-c.began>2000000000ULL&&number(c.decoder->diagnostics(),"frame_packets")==0){auto message=p.adb.shell(p.target.at("serial"),{"cat",p.dir+"/"+c.slot+".err"},2000);p.error="FrameTimeline 未输出帧数据："+message.substr(0,700);}
 }
 while(p.captures.size()>1&&host_now_ns()-p.captures.front().began>62000000000ULL&&p.captures.front().stream->exited()){auto&capture=p.captures.front();auto stem=p.dir+"/"+capture.slot;auto d=capture.decoder->diagnostics();p.retired++;p.retired_displays+=number(d,"display_frames");p.retired_targets+=number(d,"target_surface_frames");p.retired_losses+=number(d,"packet_losses");if(d["error"]!="")p.retired_error=d["error"];p.adb.shell(p.target.at("serial"),{"rm","-f",stem+".stat",stem+".err",capture.file},2000);p.captures.pop_front();}
 }catch(const std::exception&e){p.error=e.what();}}
json FrameTimelineStream::diagnostics()const{auto&p=*impl_;json r={{"source",frametimeline_source},{"decoder_contract","perfetto_v59_1_packet_state_v2"},{"error",p.error},{"decoder_error",p.retired_error},{"captures_started",p.next_slot},{"captures_retired",p.retired},{"display_frames",p.retired_displays},{"target_surface_frames",p.retired_targets},{"packet_losses",p.retired_losses},{"captures",json::array()}};for(auto&c:p.captures){auto d=c.decoder->diagnostics();for(auto key:{"display_frames","target_surface_frames","packet_losses"})r[key]=r[key].get<uint64_t>()+number(d,key);if(d["error"]!="")r["decoder_error"]=d["error"];r["captures"].push_back(d);}return r;}
std::optional<int64_t> frame_batch_boot_offset(const json& raw){
 if(!raw.contains("batch_clock_bounds")){
  if(!raw.contains("clock_mapping"))return {};
  const auto& clock=raw.at("clock_mapping");auto b=number(clock,"device_boot_ns"),m=number(clock,"device_mono_ns");
  if(!b||!m||b>INT64_MAX||m>INT64_MAX)return {};return static_cast<int64_t>(b)-static_cast<int64_t>(m);
 }
 const auto& bounds=raw.at("batch_clock_bounds");
 auto b1=number(bounds,"boot_before"),m1=number(bounds,"mono_before"),b2=number(bounds,"boot_after"),m2=number(bounds,"mono_after");
 if(!m1||!b1||m2<m1||b2<b1||b2>INT64_MAX||m2>INT64_MAX)return {};
 auto d1=static_cast<int64_t>(b1)-static_cast<int64_t>(m1),d2=static_cast<int64_t>(b2)-static_cast<int64_t>(m2);
 // Both differences are measured sequentially. Small negative offsets are possible before the first suspend.
 auto [low,high]=std::minmax(d1,d2);
 auto spread=static_cast<uint64_t>(high)-static_cast<uint64_t>(low);
 if(spread>1000000)return {};
 auto mid=low+static_cast<int64_t>(spread/2);
 return mid+(mid<0&&spread%2);
}
void FrameTimelineStream::annotate(json&raw){auto&p=*impl_;raw["jank_source"]=frametimeline_source;raw["jank_annotations"]=json::object();auto delta=frame_batch_boot_offset(raw);
 for(auto&time:raw.at("new_presented_ns")){auto ns=std::stoull(time.get<std::string>());json result=unknown("尚无目标帧分类");if(!delta)result=unknown("帧查询期间时钟漂移，无法唯一匹配系统分类");else if(!p.error.empty())result=unknown(p.error);else for(auto&c:p.captures){auto candidate=c.decoder->match(ns,*delta,raw.value("layer_name",""));if(!candidate["jank"].is_null()){if(!result["jank"].is_null()&&(result["surface_frame_token"]!=candidate["surface_frame_token"]||result["display_frame_token"]!=candidate["display_frame_token"]||result["jank"]!=candidate["jank"]||result["jank_type"]!=candidate["jank_type"])){result=unknown("重叠采集段的分类证据不一致");break;}result=candidate;}else if(result["jank"].is_null())result=candidate;}raw["jank_annotations"][time.get<std::string>()]=std::move(result);}
 p.join.enforce(raw["jank_annotations"]);raw["frametimeline_diagnostics"]=diagnostics();
}
bool FrameTimelineStream::stop(){auto&p=*impl_;if(p.stopped)return p.cleaned;p.stopped=true;for(auto&c:p.captures)if(c.reader)c.reader->terminate();try{p.cleaned=cleanup_frametimeline(p.adb.cleanup_scope(),p.target.at("serial"),p.deployment);}catch(...){p.cleaned=false;}for(auto&c:p.captures)c.stream->terminate();return p.cleaned;}
bool cleanup_frametimeline(const Adb&adb,const std::string&serial,const std::string&deployment){validate_deployment(deployment);
 const auto script="base=/data/local/tmp/perfcat/; base_p=${base%/}; v1=\"${base}v1\"; deployment="+deployment+"; dir=\"$v1/$deployment\"; ftdir=/data/misc/perfetto-traces/; ftdir_p=${ftdir%/};\n"+R"SH(
# Ownership & symlink barrier: never follow symlinked deployment dirs, receipt
# files, or trace directories (prevents cross-task signal or unlink).
[ -L "$base_p" ] || [ -L "$v1" ] || [ -L "$dir" ] && exit 1
if [ -e "$dir" ]; then
 [ -d "$dir" ] && [ -r "$dir" ] && [ -x "$dir" ] || exit 1
 for f in "$dir"/ft_*.stat "$dir"/ft_*.err; do
  [ -L "$f" ] && exit 1
 done
fi
if [ -e "$ftdir_p" ] || [ -L "$ftdir_p" ]; then
 [ ! -L "$ftdir_p" ] && [ -d "$ftdir_p" ] && [ -r "$ftdir_p" ] && [ -x "$ftdir_p" ] || exit 1
 for t in "${ftdir}"perfcat_ft_"$deployment"_ft_*.pftrace; do
  [ -L "$t" ] && exit 1
 done
fi
# Linux stat field 22 follows the final parenthesis of comm (which can contain spaces).
parse_stat(){
 case "$1" in "$pid ("*") "*) ;; *) return 1;; esac
 set -- ${1##*) }
 [ "$#" -ge 20 ] || return 1
 state=$1; shift 19; ticks=$1
 case "$ticks" in ''|*[!0-9]*) return 1;; esac
}
# A missing/reused PID or zombie has finished writing the trace. Unreadable
# evidence for a still-existing process must never authorize a signal or unlink.
probe(){
 alive=no
 for retry in 1 2; do
  [ -d "/proc/$pid" ] || return 0
  if line=$(cat "/proc/$pid/stat" 2>/dev/null) && parse_stat "$line"; then
   [ "$ticks" = "$saved" ] || return 0
   case "$state" in Z|X|x) return 0;; esac
   alive=yes; return 0
  fi
 done
 [ ! -d "/proc/$pid" ]
}
load_owner(){
 [ ! -L "$1" ] && [ -f "$1" ] || return 1
 IFS= read -r line < "$1" || return 1
 pid=${line%% *}
 case "$pid" in ''|*[!0-9]*|0) return 1;; esac
 parse_stat "$line" || return 1
 saved=$ticks
}
for f in "$dir"/ft_*.stat; do
 [ -L "$f" ] && exit 1
 [ -f "$f" ] || continue
 load_owner "$f" && probe || exit 1
 [ "$alive" = yes ] || continue
 name=$(tr '\000' '\n' < "/proc/$pid/cmdline" | head -n 1)
 probe || exit 1
 [ "$alive" = yes ] || continue
 case "$name" in perfetto|/system/bin/perfetto) ;; *) exit 1;; esac
 if ! kill -INT "$pid" 2>/dev/null; then
  probe && [ "$alive" = no ] || exit 1
 fi
done
# Share one bounded flush window across every rotating capture in this run.
for attempt in 0 1 2 3 4 5 6 7 8 9 10; do
 pending=no
 for f in "$dir"/ft_*.stat; do
  [ -L "$f" ] && exit 1
  [ -f "$f" ] || continue
  load_owner "$f" && probe || exit 1
  [ "$alive" = no ] || pending=yes
 done
 [ "$pending" = no ] && break
 [ "$attempt" != 10 ] || exit 1
 sleep 0.08
done
# Even if .stat was lost, verify no live Perfetto writer in ps still writes this
# deployment's external .pftrace before unlinking any trace file.
ft_prefix="perfcat_ft_${deployment}_ft_"
self=$$
ps_out=$(ps -A -w -o PID,ARGS 2>/dev/null) || exit 1
printf '%s\n' "$ps_out" | {
 set -f
 hdr=0; rows=0; bad=0; writer_alive=0
 while IFS= read -r line; do
  set -- $line; [ "$#" -eq 0 ] && continue
  if [ "$1" = PID ]; then hdr=1; continue; fi
  case "$1" in *[!0-9]*|'') bad=1; break;; esac
  [ "$#" -ge 2 ] || { bad=1; break; }
  rows=$((rows+1))
  [ "$1" = "$self" ] && continue
  case "$line" in *"$ft_prefix"*)
   case "$2" in perfetto|/system/bin/perfetto|sh|/system/bin/sh|*/sh) writer_alive=1; break;; esac
  ;; esac
 done
 [ "$bad" -eq 0 ] && [ "$hdr" -eq 1 ] && [ "$rows" -gt 0 ] && [ "$writer_alive" -eq 0 ]
} || exit 1
rm -f "${ftdir}"perfcat_ft_"$deployment"_ft_*.pftrace
for t in "${ftdir}"perfcat_ft_"$deployment"_ft_*.pftrace; do if [ -e "$t" ] || [ -L "$t" ]; then exit 1; fi; done
rm -f "$dir"/ft_*.err "$dir"/ft_*.stat
for f in "$dir"/ft_*.stat "$dir"/ft_*.err; do if [ -e "$f" ] || [ -L "$f" ]; then exit 1; fi; done
)SH";
 adb.shell(serial,{"sh","-c",quote(script)},2000);return true;
}
}
