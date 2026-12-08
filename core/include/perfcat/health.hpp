#pragma once
#include "common.hpp"
#include <map>
#include <set>
namespace perfcat {
class HealthTracker {
 struct Entry{std::string health="unknown",reason="尚无合格观测";uint64_t period{},until{},query_until{},changed{},sequence{},generation{},recovery_at{},recovery_sequence{},recovery_wait{};bool seen{};};
 std::map<std::string,Entry>entries_;
 unsigned period_ms_=1000;
public:
 static uint64_t period_ns(const std::string&id,unsigned period_ms);
 void reset(const std::set<std::string>&selected,uint64_t at,unsigned period_ms=1000);
 void ensure(const std::set<std::string>&selected,uint64_t at);
 void reset_sources(const std::set<std::string>&selected,uint64_t at);
 bool observe(json&values,uint64_t received,uint64_t sequence,uint64_t generation,uint64_t now,uint64_t waiting_since);
 json expire(uint64_t now);
 json invalidate(bool frames,uint64_t now,const std::string&reason);
 json invalidate_metrics(const std::set<std::string>&selected,uint64_t now,const std::string&reason);
 json snapshot()const;
 uint64_t boundary()const;
 bool all_unobservable(uint64_t now)const;
};
}
