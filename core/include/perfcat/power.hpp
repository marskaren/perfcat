#pragma once
#include "common.hpp"
#include "report_selection.hpp"
#include <map>
#include <set>
namespace perfcat {
inline bool power_metric(const std::string&id){return id=="battery_current"||id=="battery_voltage"||id=="battery_power"||id=="battery_charge"||id=="battery_energy";}
inline const char* battery_context_tag(const json& fields){
 if(fields.contains("16"))return "16";
 if(fields.contains("14")&&fields["14"].contains("observation")&&fields["14"]["observation"].value("battery_context_due",false))return "14";
 return "6";
}
json normalize_power(const json&wire,unsigned period_ms=1000);
bool power_source_available(const json&observation,const std::string&id);
json normalize_thermal(const json&wire);
class PowerAccumulator {
 struct Total {long double sum{},device_ns{};uint64_t host_ns{},count{};std::optional<double> minimum,maximum;bool resolution_limited{};std::set<std::string>methods,sources;};
 using Totals=std::map<std::string,Total>;
 Totals independent_; // Voltage and remaining-counter deltas survive a current-unit rejection.
 std::map<std::string,Totals> current_based_;
 std::map<std::string,json> unit_evidence_;
 struct CounterAnchor {uint64_t mono;int64_t charge;long double current_area;};
 std::map<std::string,CounterAnchor> anchors_;
 void check_units(json& observation);
 void accumulate(const json& observation);
 json previous_=nullptr;
 report::Ranges ranges_;
 uint64_t excluded_{},period_ns_{1000000000};
public:
 explicit PowerAccumulator(uint64_t from=0,uint64_t to=UINT64_MAX):ranges_{{from,to}}{}
 explicit PowerAccumulator(report::Ranges ranges):ranges_(report::normalize(std::move(ranges))){}
 void reset(){previous_=nullptr;anchors_.clear();}
 void begin_measurement(uint64_t from);
 // Used only on a copy of a prefix whose accepted observations precede to.
 void bound_end(uint64_t to){ranges_=report::intersection(ranges_,report::Ranges{{0,to}});}
 void observe(json& observation);
 void add(json observation){observe(observation);}
 json finish(uint64_t from,uint64_t to,const std::set<std::string>&selected)const;
};
}
