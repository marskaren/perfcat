#pragma once
#include <string_view>
namespace perfcat {
inline bool tool_jank_metric(std::string_view id) { return id=="tool_jank"||id=="tool_big_jank"; }
inline bool frame_metric(std::string_view id) {
 return id=="fps"||id=="frame_interval"||id=="slow_frames"||id=="long_frames"||id=="system_jank"||tool_jank_metric(id);
}
}
