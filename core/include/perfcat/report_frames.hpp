#pragma once
#include "report_selection.hpp"
#include <map>
#include <memory>
#include <optional>

namespace perfcat::report {
enum FrameFlag : uint32_t {
    IntervalPresent=1, IntervalValid=2, BudgetBoundary=4, SlowKnown=8, Slow=16,
    SystemPopulation=32, SystemKnown=64, SystemJank=128,
    ToolApplicable=256, ToolClassified=512, JankKnown=1024, Jank=2048,
    BigJankKnown=4096, BigJank=8192, Prev3Known=16384
};
struct FrameFact {
    uint64_t host{},device{},interval{},lower{},upper{},device_delta{},prev3{};
    uint32_t segment{},condition{},flags{};
};
struct FrameCapabilities {bool mapped=true,validity=true,budget=true,system=true,tool=true;};
struct Moments {
    uint64_t count{};
    double mean{},m2{};
    void add(double value){++count;const auto delta=value-mean;mean+=delta/count;m2+=delta*(value-mean);}
};
// Sorted runs let a live snapshot share completed frame history with its writer.
// Only the short pending run is copied when the cutoff advances.
class FrameIntervals {
    using Run=std::vector<uint64_t>;
    std::vector<std::shared_ptr<const Run>> runs_;
    Run pending_;
    uint64_t count_=0,min_=UINT64_MAX,max_=0;
    double total_ns_=0;
public:
    void add(uint64_t ns);
    void prepare();
    uint64_t rank(uint64_t one_based)const;
    double largest_sum_ns(uint64_t count)const;
    uint64_t size()const{return count_;}
    double mean_ms()const{return count_?total_ns_/count_/1e6:0;}
};
class FrameSummary {
    struct Bucket {uint64_t covered{},last{},count{};uint64_t context{};bool seen{},mixed{};};
    struct Tool {uint64_t valid{},eligible{},events{},time{},end{};};
    Ranges ranges_;
    json record_;
    FrameCapabilities caps_;
    uint64_t origin_{},duration_{};
    bool device_time_{};
    std::map<uint64_t,Bucket> buckets_;
    Moments closed_;
    FrameIntervals endpoint_intervals_,low_intervals_;
    uint64_t slow_count_{},slow_eligible_{},long_count_{},long_eligible_{};
    uint64_t population_{},classified_{},system_jank_{};
    uint64_t eligible_time_{},stutter_time_{},eligible_end_{},stutter_end_{};
    uint64_t previous_at_{},previous_delta_{},previous_context_{},pairs_{},delta_duration_{},delta_count_{};
    uint64_t small_count_{},small_eligible_{},uncertain_{};
    Tool jank_,big_;
    void add_tool(Tool&,const FrameFact&,bool known,bool event);
public:
    FrameSummary(const json& record,Ranges selection,FrameCapabilities capabilities={});
    void add(const FrameFact& frame);
    // Set the display boundary on a copy of a single, open-ended live prefix.
    void bound_end(uint64_t end){ranges_[0].end=end;duration_=end-ranges_[0].begin;}
    // Mutates only existing selected metric entries, preserving sample/quality fields.
    void finish(json& summary);
};
}
