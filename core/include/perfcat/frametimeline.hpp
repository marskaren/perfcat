#pragma once
#include "adb.hpp"
#include <span>
#include <map>
#include <deque>
namespace perfcat {
std::optional<int64_t> frame_batch_boot_offset(const json& raw);
inline constexpr const char* frametimeline_source="perfetto_frametimeline_presented_v1";
// A bounded decoder for the published Perfetto Trace / FrameTimelineEvent wire
// schema. Unknown classification bits and ambiguous frame associations stay null.
class FrameTimelineDecoder {
 struct Impl;std::unique_ptr<Impl>impl_;
public:
 explicit FrameTimelineDecoder(uint64_t pid);
 ~FrameTimelineDecoder();
 void feed(std::span<const uint8_t> bytes);
 json match(uint64_t mono_ns,int64_t boot_minus_mono,const std::string&layer)const;
 json diagnostics()const;
};
// Enforces the reverse side of the join across polls and overlapping captures:
// a system SurfaceFrame may classify at most one target presented timestamp.
class FrameTimelineJoin {
 using Token=std::pair<std::string,std::string>;
 std::map<Token,std::string> claimed_;
 std::deque<Token> order_;
public:
 void enforce(json& annotations);
};
class FrameTimelineStream {
 struct Impl;std::unique_ptr<Impl>impl_;
public:
 FrameTimelineStream(Adb adb,json target,std::string deployment,uint16_t server_port=0);
 ~FrameTimelineStream();
 void pump();
 void annotate(json& raw);
 json diagnostics()const;
 bool stop();
};
// Only the exact deployment's recorded PID/start-time pair may be signalled.
bool cleanup_frametimeline(const Adb&adb,const std::string&serial,const std::string&deployment);
}
