#pragma once
#include "export_jobs.hpp"
#include <set>

namespace perfcat {
struct ArchiveLimits {
  static constexpr uint64_t compressed = 16ULL * 1024 * 1024 * 1024;
  static constexpr uint64_t expanded = 64ULL * 1024 * 1024 * 1024;
  static constexpr uint64_t file = 16ULL * 1024 * 1024 * 1024;
  static constexpr uint64_t reserve = 2ULL * 1024 * 1024 * 1024;
  static constexpr uint64_t entries = 100000;
  static constexpr size_t block = 1024 * 1024;
};
// Returns a Windows ordinal case-folded identity after validating UTF-8,
// component/absolute path lengths, traversal, streams and reserved names.
std::wstring archive_path_key(const std::string& relative, const fs::path& stage);
void archive_check_local_path(const fs::path& path);
json archive_public_record(json record);
void archive_check_manifest(const json& manifest);
std::vector<std::string> archive_attachment_names(const json&record);

class ArchiveJobs {
  fs::path worker_, root_, records_;
  std::map<std::string,json> jobs_;
  std::map<std::string,std::string> commands_;
  std::unique_ptr<Process> process_;
  std::string running_;
  uint64_t cancelled_at_{};
  void persist(const json& job);
  void cleanup(json& job);
public:
  ArchiveJobs(fs::path worker_exe, fs::path job_root, fs::path record_root);
  ~ArchiveJobs();
  json export_record(const json& record, const fs::path& sealed_db,
                     const fs::path& output_file, const std::string& command_id,
                     const std::string& storage_layout="row_blocks_v1",const std::string& display_root="");
  json import_record(const fs::path& source_file, const std::string& command_id,
                     bool force_copy=false, const fs::path& catalog_database={},
                     bool recover_partial=false, const std::string& expected_archive_sha256={});
  json get(const std::string& id) const;
  json snapshot() const;
  void tick(bool allow_start=true);
  bool busy() const;
  bool running() const { return process_ != nullptr; }
  json cancel(const std::string& id);
  json retry(const std::string& id);
  json acknowledge_import(const std::string& id);
};
}
