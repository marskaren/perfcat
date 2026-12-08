#pragma once
#include "common.hpp"
#include "process.hpp"
#include <map>
#include <memory>
#include <future>

namespace perfcat {
class ExportJobs {
  fs::path worker_, root_;
  std::map<std::string,json> jobs_;
  std::map<std::string,std::string> commands_;
  std::unique_ptr<Process> process_;
  std::string running_;
  uint64_t cancelled_at_{};
  bool resource_paused_{};
  std::string resource_reason_;
  std::map<std::string,std::future<std::string>> cleanup_;
  void cleanup_staging(const json& job);
  void persist(const json& job);
  bool recover_published(json& job);
public:
  explicit ExportJobs(fs::path worker_exe, fs::path job_root = {});
  ~ExportJobs();
  json submit(const json& record,const fs::path& sealed_session_db,const fs::path& output_dir,const std::string& command_id,const std::string& display_root = "");
  json preparation_jobs() const;
  json preparation_input(const std::string& id) const;
  json complete_preparation(const std::string& id,uint64_t generation,const json& prepared_record);
  json fail_preparation(const std::string& id,uint64_t generation,const std::string& error);
  json get(const std::string& id);
  json snapshot() const;
  void tick(bool allow_start=true);
  void set_resource_pressure(bool paused,const std::string& reason="");
  bool running() const { return process_ != nullptr; }
  bool busy() const;
  json cancel(const std::string& id);
  json retry(const std::string& id);
};
void export_write_json(const fs::path& path,const json& value);
json export_read_json(const fs::path& path);
void export_sync_file(const fs::path& path);
bool export_try_claim(const fs::path& path);
}
