#pragma once
#include "common.hpp"
#include "report_selection.hpp"
#include "report_observer.hpp"
#include <memory>
namespace perfcat {
class QualityAccumulator {
 struct Impl;std::unique_ptr<Impl> impl_;
public:
 explicit QualityAccumulator(uint64_t from_ns=0,uint64_t to_ns=UINT64_MAX);
 explicit QualityAccumulator(report::Ranges selection);
 ~QualityAccumulator();
 QualityAccumulator(const QualityAccumulator&);
 QualityAccumulator&operator=(const QualityAccumulator&);
 QualityAccumulator(QualityAccumulator&&) noexcept;
 QualityAccumulator&operator=(QualityAccumulator&&) noexcept;
 void add(const json& sample);
 void observe(QualityObserver*observer);
 // Only bound a snapshot whose processed receipt times precede this endpoint.
 void bound_end(uint64_t to_ns);
 json finish(const json& record);
};
}
