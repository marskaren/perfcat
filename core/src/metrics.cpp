#include "perfcat/metrics.hpp"
#include "perfcat/observations.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
namespace perfcat {
CpuResult cpu_delta(const CpuReading&a,const CpuReading&b){
 CpuResult r;auto invalid=[&](const char*s){r.reason=s;return r;};
 if(b.mono_ns<=a.mono_ns||b.boot_ns<=a.boot_ns)return invalid("时间源重置，重新建立基线");
 auto mono=b.mono_ns-a.mono_ns;
 if(!awake_interval(a.boot_ns,a.mono_ns,b.boot_ns,b.mono_ns))return invalid("检测到设备休眠，重新建立基线");
 // Single-core-equivalent CPU depends only on this process and awake time.
 // A restricted /proc/stat or unavailable online set must not discard it.
 bool app_valid=a.app_valid&&b.app_valid&&a.pid==b.pid&&a.start_ticks==b.start_ticks&&a.clock_ticks==b.clock_ticks&&b.clock_ticks&&b.user>=a.user&&b.system>=a.system;
 uint64_t app_ticks=app_valid?(b.user-a.user)+(b.system-a.system):0;
 if(app_valid)r.app=100.0*static_cast<double>(app_ticks)/b.clock_ticks/(static_cast<double>(mono)/1e9);
 else r.reason="进程累计计数不足或身份变化";
 r.hotplug_reset=a.online_valid&&b.online_valid&&a.online!=b.online;
 if(!a.system_valid||!b.system_valid||!a.online_valid||!b.online_valid)return invalid("等待有效整机累计计数与在线核心集合");
 if(r.hotplug_reset)return invalid("CPU在线集合变化，整机口径重新建立基线");
 uint64_t total=0,busy=0;for(size_t i=0;i<8;i++){if(b.total[i]<a.total[i])return invalid("累计计数下降，重新建立基线");auto d=b.total[i]-a.total[i];total+=d;if(i!=3&&i!=4)busy+=d;}
 if(total==0)return invalid("累计时间不足，重新建立基线");r.system=100.0*busy/total;
 if(app_valid)r.normalized=100.0*app_ticks/total;
 return r;
}
static json nullable(std::optional<double> v){return v?json(*v):json(nullptr);}
json interval_statistics(const std::vector<double>& intervals,std::optional<double> fps,const std::string& expectation){
 json r={{"interval_count",intervals.size()},{"small_sample",intervals.size()<100},{"p95_ms",nullptr},{"p99_ms",nullptr},{"long_count",nullptr},{"long_ratio",nullptr},{"slow_count",nullptr},{"slow_ratio",nullptr},{"budget_eligible_count",0}};
 if(intervals.empty())return r;auto sorted=intervals;std::sort(sorted.begin(),sorted.end());auto n=sorted.size();r["p95_ms"]=sorted[static_cast<size_t>(std::ceil(.95*n))-1];r["p99_ms"]=sorted[static_cast<size_t>(std::ceil(.99*n))-1];auto lng=std::count_if(intervals.begin(),intervals.end(),[](double x){return x>100;});r["long_count"]=lng;r["long_ratio"]=100.0*lng/n;
 if(fps&&*fps>0&&expectation!="on_demand"){auto slow=std::count_if(intervals.begin(),intervals.end(),[&](double x){return x>1500.0 / *fps;});r["slow_count"]=slow;r["slow_ratio"]=100.0*slow/n;r["budget_eligible_count"]=n;}return r;
}
json frame_statistics(const std::vector<Frame>& frames,const std::vector<Window>& windows,const std::vector<Condition>& conditions,uint64_t from,uint64_t to,const std::set<std::string>& sel){
 if(to<=from)throw Error("invalid_range","分析区间必须具有正时长");
 auto complete=[&](uint64_t a,uint64_t b){uint64_t cursor=a;for(auto&w:windows){if(!w.complete||w.end_ns<=cursor)continue;if(w.start_ns>cursor)return false;cursor=std::max(cursor,w.end_ns);if(cursor>=b)return true;}return false;};
 uint64_t effective=0,count=0,observed=0,classified=0,janky=0;for(auto&w:windows)if(w.complete&&w.end_ns>from&&w.start_ns<to)effective+=std::min(to,w.end_ns)-std::max(from,w.start_ns);
 std::vector<double> ints;size_t eligible=0,slow=0,boundary=0;uint64_t last=0;std::string last_segment;bool have=false;
 for(auto&f:frames){bool in=f.timestamp_ns>=from&&f.timestamp_ns<to;if(in){observed++;if(complete(f.timestamp_ns,f.timestamp_ns+1)){count++;if(f.jank.has_value()){classified++;if(*f.jank)janky++;}}}
  if(have&&in&&f.timestamp_ns>last&&f.segment==last_segment&&complete(last,f.timestamp_ns+1)){
   double ms=(f.timestamp_ns-last)/1e6;ints.push_back(ms);bool cross=false;Condition current;for(auto&c:conditions){if(last<c.time_ns&&c.time_ns<=f.timestamp_ns)cross=true;if(c.time_ns<=f.timestamp_ns)current=c;}
   if(cross)boundary++;else if(current.target_fps&&*current.target_fps>0&&current.expectation!="on_demand"){eligible++;if(ms>1500.0 / *current.target_fps)slow++;}
  }
  if(!have||f.timestamp_ns>last){last=f.timestamp_ns;last_segment=f.segment;have=true;}
 }
 json r={{"observed_frame_count",observed},{"valid_frame_count",count},{"valid_time_ns",dec(effective)},{"applicable_time_ns",dec(to-from)},{"coverage",100.0*effective/(to-from)},{"interval_count",ints.size()},{"budget_boundary_count",boundary},{"budget_eligible_count",eligible},{"small_sample",ints.size()<100}};
 auto stats=interval_statistics(ints,std::nullopt,"unknown");if(sel.contains("fps"))r["fps"]=effective?json(count*1e9/effective):json(nullptr);if(sel.contains("frame_interval")){r["p95_ms"]=stats["p95_ms"];r["p99_ms"]=stats["p99_ms"];}if(sel.contains("long_frames")){r["long_count"]=stats["long_count"];r["long_ratio"]=stats["long_ratio"];}if(sel.contains("slow_frames")){r["slow_count"]=eligible?json(slow):json(nullptr);r["slow_ratio"]=eligible?json(100.0*slow/eligible):json(nullptr);}if(sel.contains("system_jank")){r["jank_count"]=classified?json(janky):json(nullptr);r["jank_ratio"]=classified?json(100.0*janky/classified):json(nullptr);r["classification_coverage"]=count?json(100.0*classified/count):json(nullptr);}return r;
}
}
