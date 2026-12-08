#include "perfcat/report_analysis.hpp"
#include "perfcat/report_dataset.hpp"
#include "perfcat/report_projection.hpp"
#include "perfcat/report_comparison.hpp"
#include "perfcat/report_index.hpp"
#include <memory>
#include <array>
#include <map>
#include <unordered_map>

namespace {
using namespace perfcat::report;
struct Slot {json metadata;json row_columns=nullptr;std::map<std::pair<std::string,std::string>,size_t> compact_columns;std::unordered_map<std::string,std::vector<json>> compact_rows;std::optional<json> ready_row;std::vector<std::pair<std::string,size_t>> cache_packets;size_t seal_cursor=0;bool validating=false;ResourceColumns facts;std::unique_ptr<ResourceTask> task;std::unique_ptr<Dataset> dataset;std::unique_ptr<AnalysisTask> analysis;std::unique_ptr<ProjectionTask> projection;bool sealed=false;};
std::array<std::unique_ptr<Slot>,3> records;
std::string output;
Slot& record(unsigned slot) {
    if (slot>=records.size()||!records[slot]) throw Failure("record_slot", "数据槽不存在");
    return *records[slot];
}
template<class F> int guard(F operation) {
    try {operation();return 1;}
    catch (const Failure& e) {output=json{{"error",e.code},{"message",e.what()}}.dump();}
    catch (const std::exception& e) {output=json{{"error","analysis_input"},{"message",e.what()}}.dump();}
    return 0;
}
}
extern "C" {
const char* ra_result() {return output.c_str();}
int ra_open(unsigned slot,const char* metadata,unsigned count) {
    return guard([&]{
        if (slot>=records.size()) throw Failure("record_budget","最多两份记录");
        auto next=std::make_unique<Slot>();
        next->metadata=json::parse(metadata);
        if (next->metadata.at("format")!=analysis_version) throw Failure("format_version","不支持的报告格式");
        next->facts.resize(count);
        records[slot]=std::move(next);
    });
}
void* ra_column(unsigned slot,unsigned index) {
    void* value=nullptr;
    guard([&]{auto& d=record(slot);if(d.sealed)throw Failure("sealed","已封存数据只读");value=d.facts.column(index);});
    return value;
}
int ra_seal(unsigned slot) {return guard([&]{auto& d=record(slot);d.facts.validate(d.metadata);d.sealed=true;});}
int ra_begin(unsigned slot,const char* selection) {return guard([&]{auto& d=record(slot);d.row_columns=nullptr;if(!d.sealed)throw Failure("unsealed","数据未校验");if(d.dataset)d.analysis=std::make_unique<AnalysisTask>(*d.dataset,json::parse(selection));else d.task=std::make_unique<ResourceTask>(d.facts,d.metadata,json::parse(selection));});}
int ra_row_columns(unsigned slot,const char* columns){return guard([&]{auto value=json::parse(columns);if(!value.is_array()||value.size()>1024)throw Failure("row_columns","无效的导出列");for(const auto&column:value)if(!column.is_array()||column.size()<2||!column[0].is_string()||!column[1].is_string())throw Failure("row_columns","无效的导出列");record(slot).row_columns=std::move(value);});}
int ra_row_begin(unsigned slot,const char*selection,const char*columns){return guard([&]{
 auto&d=record(slot);if(!d.sealed||!d.dataset)throw Failure("unsealed","数据未校验");
 if(!ra_row_columns(slot,columns))throw Failure("row_columns","无效的导出列");
 const auto spec=json::parse(selection);const auto selected=resolve(d.dataset->metadata,spec);d.ready_row.reset();d.analysis.reset();
 if(!d.compact_rows.contains(selected.identity)){d.analysis=std::make_unique<AnalysisTask>(*d.dataset,spec);return;}
 const auto&cached=d.compact_rows.at(selected.identity);auto metrics=json::object();
 for(const auto&column:d.row_columns){const auto id=column[0].get<std::string>(),stat=column[1].get<std::string>();const auto field=d.compact_columns.find({id,stat});metrics[id][stat]=field!=d.compact_columns.end()&&field->second<cached.size()?cached[field->second]:json(nullptr);}
 auto value=selected.result(d.dataset->metadata);d.ready_row=json{{"duration_ns",value.at("duration_ns")},{"selection_hash",value.at("selection_hash")},{"labels",value.at("labels")},{"summary",{{"metrics",metrics}}}};
 });}
int ra_step(unsigned slot,unsigned budget) {
    int state=-1;
    if(!guard([&]{auto&d=record(slot);if(d.ready_row){output=d.ready_row->dump();d.ready_row.reset();state=1;}}))return -1;if(state==1)return 1;
    if(!guard([&]{auto& d=record(slot);if(d.analysis){state=d.analysis->step(budget)?1:0;if(state==1){auto value=d.analysis->finish();if(!d.row_columns.is_null()){auto metrics=json::object();for(const auto&column:d.row_columns){const auto id=column[0].get<std::string>(),stat=column[1].get<std::string>();metrics[id][stat]=value["summary"]["metrics"].contains(id)?value["summary"]["metrics"][id].value(stat,json(nullptr)):json(nullptr);}value={{"duration_ns",value.at("duration_ns")},{"selection_hash",value.at("selection_hash")},{"labels",value.at("labels")},{"summary",{{"metrics",metrics}}}};}output=value.dump();d.analysis.reset();}}else{if(!d.task)throw Failure("no_task","没有分析任务");state=d.task->step(budget)?1:0;if(state==1){output=d.task->finish().dump();d.task.reset();}}}))return -1;
    return state;
}
int ra_cancel(unsigned slot) {return guard([&]{record(slot).task.reset();record(slot).analysis.reset();record(slot).projection.reset();});}
int ra_close(unsigned slot) {return guard([&]{if(slot>=records.size())throw Failure("record_slot","数据槽不存在");records[slot].reset();});}
int ra_dataset_open(const char* metadata,const char* counts){return guard([&]{
    auto next=std::make_unique<Slot>();next->dataset=std::make_unique<Dataset>();next->dataset->metadata=json::parse(metadata);next->dataset->allocate(json::parse(counts));records[2]=std::move(next);
});}
void* ra_dataset_column(unsigned index){void* pointer=nullptr;guard([&]{auto&d=record(2);if(!d.dataset||d.sealed)throw Failure("sealed","数据不可修改");pointer=d.dataset->column(index);});return pointer;}
int ra_dataset_seal(){return guard([&]{auto&d=record(2);d.dataset->validate();d.sealed=true;});}
int ra_dataset_seal_step(){int state=-1;if(!guard([&]{auto&d=record(2);
 if(!d.validating){d.dataset->validate(false);d.validating=true;if(d.dataset->metadata.contains("resource_index_version")){const auto cached=index_header(*d.dataset).value("cached_results",json::object());for(const auto&[hash,index]:cached.items())d.cache_packets.emplace_back(hash,index.get<size_t>());}}
 if(d.seal_cursor<d.cache_packets.size()){const auto&[hash,index]=d.cache_packets[d.seal_cursor++];const auto metrics=validated_row_metrics(*d.dataset,index);auto&cells=d.compact_rows[hash];cells.resize(d.compact_columns.size());
  // Column names/schema are shared across all Label rows. Keep exact JSON
  // scalar types, avoiding thousands of repeated maps and string allocations.
  for(const auto&[id,metric]:metrics.items())for(const auto&[stat,cell]:metric.items()){auto[it,inserted]=d.compact_columns.try_emplace({id,stat},d.compact_columns.size());if(cells.size()<=it->second)cells.resize(it->second+1);cells[it->second]=cell;}
 }
 state=d.seal_cursor==d.cache_packets.size()?1:0;if(state==1)d.sealed=true;
 }))return -1;return state;}
int ra_dataset_commit(unsigned destination){return guard([&]{if(destination>1||!record(2).sealed)throw Failure("record_slot","替换目标或候选数据无效");records[destination]=std::move(records[2]);});}
int ra_project_begin(unsigned slot,const char*selection,const char*options){return guard([&]{auto&d=record(slot);if(!d.sealed||!d.dataset)throw Failure("dataset_unavailable","完整分析数据不可用");d.projection=std::make_unique<ProjectionTask>(*d.dataset,json::parse(selection),json::parse(options));});}
int ra_project_step(unsigned slot,unsigned budget){int state=-1;if(!guard([&]{auto&d=record(slot);if(!d.projection)throw Failure("no_projection","没有曲线任务");state=d.projection->step(budget)?1:0;if(state==1){output=d.projection->finish().dump();d.projection.reset();}}))return -1;return state;}
int ra_compare(const char*a,const char*b,const char*options){return guard([&]{output=compare(json::parse(a),json::parse(b),json::parse(options)).dump();});}
}
