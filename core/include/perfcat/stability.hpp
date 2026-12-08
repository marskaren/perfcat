#pragma once
#include <algorithm>
#include <optional>
#include <vector>
namespace perfcat {
inline std::optional<double> fps_med_range(std::vector<double> values){
 if(values.empty())return std::nullopt;std::sort(values.begin(),values.end());auto n=values.size();double median=n%2?values[n/2]:(values[n/2-1]+values[n/2])/2;size_t within=0;for(auto v:values)within+=5*v>=4*median&&5*v<=6*median;return 100.0*within/n;
}
}
