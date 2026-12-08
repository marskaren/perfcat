#pragma once
#include "common.hpp"
#include <deque>
namespace perfcat {
inline constexpr const char* tool_jank_algorithm="perfcat_presented_jank_v1";
json tool_jank_definition();
bool tool_jank_status_valid(const std::string& status);
// Only verified, ordered presentations enter this classifier. A gap creates
// a new epoch; a lack of new presentations does not itself prove a gap.
class ToolJankClassifier {
 struct Interval {uint64_t begin,end;bool jank,big;};
 uint64_t last_=0,epoch_=0,valid_=0,eligible_=0,jank_=0,big_=0,evaluated_=0;
 std::string context_,reset_reason_="unverified_continuity";
 std::deque<uint64_t> history_;
 std::deque<Interval> rolling_;
public:
 void reset(const std::string& reason="unverified_continuity");
 json push(uint64_t timestamp,bool continuous,const std::string&context,bool boundary=false,bool applicable=true);
 json metric(bool big)const;
 uint64_t epoch()const{return epoch_;}
};
// Aggregates unique captured events, never overlapping rolling card values.
class ToolJankSummary {
 uint64_t from_,to_,valid_=0,eligible_=0,events_=0,time_=0,union_end_=0;
public:
 ToolJankSummary(uint64_t from,uint64_t to):from_(from),to_(to){}
 void add(bool valid,const json&classification,uint64_t end,uint64_t interval);
 json finish()const;
};
}
