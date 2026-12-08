#pragma once
// Portable report contract. No database, filesystem, process or UI dependencies.
#include "json.hpp"
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace perfcat::report {
using json = nlohmann::json;
inline constexpr const char* analysis_version = "perfcat-report-analysis-v1";
struct Failure : std::runtime_error {
    std::string code;
    Failure(std::string c, std::string message) : std::runtime_error(std::move(message)), code(std::move(c)) {}
};
struct Range {
    uint64_t begin{}, end{};
    bool operator==(const Range&) const = default;
};
using Ranges = std::vector<Range>;
uint64_t integer(const json& value);
Ranges normalize(Ranges ranges);
Ranges intersection(const Ranges& a, const Ranges& b);
Ranges subtract(const Ranges& a, const Ranges& b);
uint64_t duration(const Ranges& ranges);
uint64_t overlap(const Ranges& ranges, uint64_t begin, uint64_t end);
bool contains(const Ranges& ranges, uint64_t point);
bool encloses(const Ranges& ranges, uint64_t begin, uint64_t end);
json encode(const Ranges& ranges);
Ranges decode_ranges(const json& value);
struct Selection {
    Ranges ranges;
    json labels = json::array();
    std::string identity;
    json result(const json& metadata) const;
};
// metadata contains immutable identity, record_range, available_ranges and labels.
// Selection time bounds are resolved here, never accepted from a web caller.
Selection resolve(const json& metadata, const json& specification);
std::string sha256(const void* data, size_t bytes);
inline std::string sha256(const std::string& text) { return sha256(text.data(), text.size()); }
}
