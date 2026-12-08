#pragma once
#include "common.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <functional>
namespace perfcat {
struct ProcessResult{int exit_code{};std::string out,err;bool timed_out{};};
class Process {
 struct Impl;
 std::unique_ptr<Impl> impl_;
public:
 Process(const fs::path& executable,const std::vector<std::string>& args);
 ~Process();
 Process(const Process&)=delete;Process&operator=(const Process&)=delete;
 bool read(std::vector<uint8_t>& bytes,uint32_t timeout_ms);
 bool write(const std::vector<uint8_t>& bytes);
 void close_input();
 void terminate();
 bool exited()const;
 int exit_code()const;
 std::string error_text()const;
};
ProcessResult run_process(const fs::path& exe,const std::vector<std::string>&args,uint32_t timeout_ms=5000,size_t max_output=4*1024*1024,std::function<bool()> cancelled={});
std::string sha256_file(const fs::path& path);
}
