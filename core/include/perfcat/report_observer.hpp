#pragma once
#include "common.hpp"
#include <functional>
namespace perfcat {
// The original reducers emit their own contributions while building an index.
// No second set of sampling/TTL/applicability rules lives in the index builder.
struct SampleObserver {
 virtual ~SampleObserver()=default;
 virtual void row(uint64_t at)=0;
 virtual void observation(const std::string&id,uint64_t at,const json&metric)=0;
 virtual void count(const std::string&id,uint64_t at,std::optional<double>numeric)=0;
 virtual void weight(const std::string&id,uint64_t begin,uint64_t end,double value,double weight)=0;
 virtual void details(const std::string&id,uint64_t at,const json&value)=0;
};
struct QualityObserver {
 virtual ~QualityObserver()=default;
 virtual void span(const std::string&id,uint64_t begin,uint64_t end,uint64_t effective,uint64_t applicable,uint64_t missing,uint64_t unknown,uint64_t excluded,bool loss,const json&clock,std::optional<double>value,const json&exclusions)=0;
};
}
