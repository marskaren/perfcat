#pragma once
#include "common.hpp"
#include <istream>
#include <ostream>
namespace perfcat {
constexpr uint32_t max_control_bytes=1048576;
bool read_message(std::istream& input,json& message);
void write_message(std::ostream& output,const json& message);
void validate_command(const json& command);
}
