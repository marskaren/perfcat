#pragma once
#include "common.hpp"
#include "sample_statistics.hpp"
#include "sqlite3.h"
#include "raw_blocks.hpp"
#include <map>
#include <mutex>
namespace perfcat {
struct SummaryPrefix;
struct FrameBucketCache;
struct FrameSummaryPrefix;
namespace report {struct Dataset;}
class Storage {
 friend struct StorageTestAccess;
 fs::path root_;
#ifdef _WIN32
 void* data_lock_{};
#else
 int data_lock_{-1};
#endif
 sqlite3* catalog_{};
 sqlite3* active_{};
 std::string active_id_;
 void release_data_lock();
 std::unique_ptr<RawBlockStore>blocks_;json watermark_=json::object();
 std::mutex timeline_mutex_;
 std::mutex summary_cache_mutex_;std::map<std::string,json>summary_cache_;
 std::mutex summary_prefix_mutex_;std::map<std::string,std::shared_ptr<SummaryPrefix>>summary_prefixes_;
 std::mutex frame_summary_mutex_;std::shared_ptr<FrameSummaryPrefix>frame_summary_prefix_;
 std::mutex frame_cache_mutex_;std::shared_ptr<FrameBucketCache>frame_cache_;
 uint64_t last_catalog_ns_{};json last_catalog_state_;
 void catalog_record(const json& record);
 void recover_maintenance();
 json run_recovery(json job);
public:
 explicit Storage(fs::path root);
 ~Storage();
 Storage(const Storage&)=delete;
 Storage& operator=(const Storage&)=delete;
 fs::path root()const{return root_;}
 json watermark()const{return watermark_;}
 void begin(json& record);
 void update(const json& record);
 json confirm_cleanup(const std::string&id,const std::string&task,bool all_op_deployments_confirmed=true);
 std::optional<json> confirm_record_cleanup_if_applicable(const std::string&id,const std::string&task,bool all_op_deployments_confirmed=false);
 void append(const json& sample,const json*marker_row=nullptr,const json*record_snapshot=nullptr);
 void marker(const json& marker);
 void marker_with_conditions(const json&marker,const json&record);
 void seal(json& record);
 void recover();
 json history(size_t offset=0,size_t limit=50,const std::string&query="",const json&filters=json::object());
 json record(const std::string& id);
 json read(const std::string& id,size_t offset,size_t limit,std::optional<std::pair<double,double>> interval=std::nullopt,const json* frozen_record=nullptr,std::function<void()> checkpoint={});
 void save_operation(const std::string& instance,const std::string& operation,const json& state);
 void interrupt_start_operations();
 json pending_operation_cleanup();
 std::optional<json> operation(const std::string& instance,const std::string& operation);
 json edit_metadata(const std::string&id,const std::string&expected,const json&changes);
 json reanalyze(const std::string&id,const std::string&expected,const json&config);
 json queue_maintenance(const std::string&type,const std::string&id,const json&payload);
 json run_maintenance(const std::string&job_id);
 json maintenance(const std::string&job_id);
 json maintenance_list();
 json retry_maintenance(const std::string&job_id);
 json disk_usage(const std::string&id);
 json register_import(const std::string&job_id,json record,const fs::path&published_dir);
 fs::path record_path(const json&record)const;
 fs::path save_directory()const;
 void set_save_directory(const fs::path&path);
 void reset_save_directory();
 void release_failed_writer(json& record);
 json preserve_recovery(const std::string& id);
 bool has_pending_recovery();
 json edit_scene(const std::string&id,const std::string&marker,const std::string&expected,const json&changes);
 json timeline(const json&record,const json&request,std::function<void()> checkpoint={});
 std::shared_ptr<report::Dataset> report_dataset(const json&record,std::function<void()> checkpoint={});
 json label_summary(const json&record,const json&selection,std::function<void()> checkpoint={});
 json edit_live_scene(json record,const std::string&marker,const std::string&expected,const json&changes,uint64_t now);
};

}
