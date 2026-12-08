#include "perfcat/frame_projection.hpp"
#include "sqlite3.h"
#include <algorithm>
#include <map>

namespace perfcat {
namespace {
struct Query {
 sqlite3* db;sqlite3_stmt* p=nullptr;
 Query(sqlite3* database,const std::string& sql):db(database){if(sqlite3_prepare_v2(db,sql.c_str(),-1,&p,nullptr)!=SQLITE_OK)throw Error("frame_projection",sqlite3_errmsg(db));}
 ~Query(){sqlite3_finalize(p);}
 bool next(){auto rc=sqlite3_step(p);if(rc==SQLITE_ROW)return true;if(rc!=SQLITE_DONE)throw Error("frame_projection",sqlite3_errmsg(db));return false;}
 uint64_t n(int col)const{return static_cast<uint64_t>(sqlite3_column_int64(p,col));}
 std::string text(int col)const{auto s=sqlite3_column_text(p,col);return s?reinterpret_cast<const char*>(s):"";}
 bool has(int col)const{return sqlite3_column_type(p,col)!=SQLITE_NULL;}
};
struct Coverage {uint64_t end=0,ns=0;void add(uint64_t a,uint64_t b){if(b>std::max(a,end))ns+=b-std::max(a,end);end=std::max(end,b);}};
struct Bucket {Coverage frames,jank,big;uint64_t count=0,janks=0,bigs=0;std::string context;bool mixed=false;};
}
std::set<std::string> project_frames(sqlite3*db,uint64_t origin,uint64_t from,uint64_t to,uint64_t sequence,
 const std::vector<std::string>&ids,const std::function<void(const std::string&,uint64_t,std::optional<double>)>&emit,const std::function<void()>&checkpoint,bool device_time){
 std::set<std::string> columns,handled;Query schema(db,"PRAGMA table_info(frames)");while(schema.next())columns.insert(schema.text(1));
 if(!columns.contains("interval_valid")||!columns.contains("host_lower_ns"))return handled;
 for(auto&id:ids)if(id=="fps"||id=="frame_interval"||((id=="tool_jank"||id=="tool_big_jank")&&columns.contains(id)))handled.insert(id);
 if(handled.empty()||to<=from)return handled;
 const bool need_buckets=handled.contains("fps")||handled.contains("tool_jank")||handled.contains("tool_big_jank");
 // Older FPS-only records did not persist interval_ns. Preserve their scalar
 // projection instead of replacing every historical point with an unknown.
 {Query intervals(db,"SELECT 1 FROM frames WHERE interval_valid=1 AND interval_ns>0 AND sequence<=?1 LIMIT 1");sqlite3_bind_int64(intervals.p,1,static_cast<int64_t>(std::min<uint64_t>(sequence,INT64_MAX)));if(!intervals.next())return {};}
 constexpr uint64_t second=1000000000ULL;
 from=std::max(from,origin);to=std::min(to,origin+28800*second);
 // Include the closing endpoint after 'to': it can prove an earlier empty
 // second. Never expose its future interval point before the display cutoff.
 auto extras=columns.contains("tool_jank")?",tool_jank,tool_big_jank,tool_jank_status":",NULL,NULL,NULL";
 Query rows(db,"SELECT host_ns,interval_ns,interval_valid,segment,condition_id,budget_boundary"+std::string(extras)+" FROM frames WHERE host_ns>=?1 AND sequence<=?2 ORDER BY host_ns,timestamp_ns");
 sqlite3_bind_int64(rows.p,1,static_cast<int64_t>(from));sqlite3_bind_int64(rows.p,2,static_cast<int64_t>(std::min<uint64_t>(sequence,INT64_MAX)));
 std::map<uint64_t,Bucket> buckets;uint64_t previous=0,last_point=0;std::string previous_context;size_t scanned=0;bool closed_through_end=false;
 auto point=[&](uint64_t at,std::optional<double> value){if(handled.contains("frame_interval")&&at>=from&&at<=to){emit("frame_interval",at,value);last_point=at;}};
 while(rows.next()){
  if(checkpoint&&++scanned%128==0)checkpoint();auto at=rows.n(0),delta=rows.n(1);auto context=rows.text(3)+(device_time?"":"/"+rows.text(4));
  bool valid=rows.n(2)==1&&delta>0&&delta<=at;auto begin=valid?at-delta:at;
  if(at>=to&&begin>=to)break;
  if(need_buckets&&at>=from&&at<to)buckets[(at-origin)/second].count++;
  if(valid){
   if(begin<to&&at>=to)closed_through_end=true;
   if(previous&&(begin!=previous||context!=previous_context))point(std::max(from,begin),std::nullopt);
   point(at,delta/1e6);
   auto lo=std::max(begin,from),hi=std::min(at,to);
   if(need_buckets&&hi>lo)for(auto k=(lo-origin)/second;k<=(hi-1-origin)/second;++k){
    auto&b=buckets[k];auto a=std::max(lo,origin+k*second),z=std::min(hi,origin+(k+1)*second);
    b.frames.add(a,z);if(b.context.empty())b.context=context;else if(b.context!=context)b.mixed=true;
    if(rows.text(8)=="classified"){if(rows.has(6))b.jank.add(a,z);if(rows.has(7))b.big.add(a,z);}
   }
  }else point(at,std::nullopt);
  if(need_buckets&&at>=from&&at<to&&valid&&rows.text(8)=="classified"){auto&b=buckets[(at-origin)/second];b.janks+=rows.n(6)!=0;b.bigs+=rows.n(7)!=0;}
  previous=at;previous_context=context;
 }
 // A still open tail remains unknown, even when it lasts longer than 3 s.
 if(last_point&&last_point<to&&!closed_through_end)point(last_point+1,std::nullopt);
 const auto first=(from-origin+second-1)/second,last=(to-origin)/second;
 for(auto k=first;need_buckets&&k<last;++k){
  if(checkpoint&&k%128==0)checkpoint();auto&b=buckets[k];auto at=origin+(k+1)*second;bool complete=b.frames.ns==second&&!b.mixed;
  if(handled.contains("fps"))emit("fps",at,complete?std::optional<double>(static_cast<double>(b.count)):std::nullopt);
  if(handled.contains("tool_jank"))emit("tool_jank",at,complete&&b.jank.ns==second?std::optional<double>(static_cast<double>(b.janks)):std::nullopt);
  if(handled.contains("tool_big_jank"))emit("tool_big_jank",at,complete&&b.big.ns==second?std::optional<double>(static_cast<double>(b.bigs)):std::nullopt);
 }
 return handled;
}
}
