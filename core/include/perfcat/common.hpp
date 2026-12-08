#pragma once
#include "json.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
namespace perfcat {
using json = nlohmann::json;
namespace fs = std::filesystem;
uint64_t host_now_ns();
std::string utc_timestamp();
std::string unique_id();
std::string utf8_path(const fs::path& path);
fs::path from_utf8(const std::string& path);
fs::path module_path();
inline std::string dec(uint64_t value) { return std::to_string(value); }
inline uint64_t number(const json& j, const char* name, uint64_t fallback=0) {
  if (!j.contains(name) || j.at(name).is_null()) return fallback;
  if (j.at(name).is_string()) return std::stoull(j.at(name).get<std::string>());
  return j.at(name).get<uint64_t>();
}
struct Error : std::runtime_error { std::string code; json candidates; Error(std::string c,std::string m):std::runtime_error(std::move(m)),code(std::move(c)){} };
}
