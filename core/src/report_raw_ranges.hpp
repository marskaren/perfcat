#pragma once
// Numeric bounds are parsed by Core before constructing SQLite predicates.
inline std::string report_range_where(const json&ranges,const std::string&lower,const std::string&upper){
 std::string expression=" WHERE (0";for(const auto&range:ranges){const auto lo=perfcat::report::integer(range.at(0)),hi=perfcat::report::integer(range.at(1));expression+=" OR ("+lower+">="+std::to_string(lo)+" AND "+upper+"<"+std::to_string(hi)+")";}return expression+")";
}
