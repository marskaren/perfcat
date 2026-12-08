#pragma once
// Native-only adapter: SQLite reads immutable frame facts; all statistics live
// in report_frames.cpp, also compiled into the offline WASM module.
#include "perfcat/report_frames.hpp"
#include "perfcat/common.hpp"
#include "sqlite3.h"
#include <functional>
#include <set>

namespace perfcat {
struct FrameCursor {
 uint64_t host=0,device=0,row=0;
 std::map<std::string,uint32_t> segments,conditions;
};
struct FrameReadWindow {
 uint64_t begin,end;
 FrameCursor* cursor;
};
inline bool read_report_frames(sqlite3* db,const json& record,const std::function<void(const report::FrameFact&)>& visitor,
                               report::FrameCapabilities& capabilities,std::function<void()> checkpoint={},const FrameReadWindow* window=nullptr) {
    struct Query {
        sqlite3_stmt* p{};sqlite3* db;
        Query(sqlite3* d,const std::string& sql):db(d){if(sqlite3_prepare_v2(d,sql.c_str(),-1,&p,nullptr)!=SQLITE_OK)throw Error("frame_source",sqlite3_errmsg(d));}
        ~Query(){sqlite3_finalize(p);}
        bool next(){auto rc=sqlite3_step(p);if(rc==SQLITE_ROW)return true;if(rc!=SQLITE_DONE)throw Error("frame_source",sqlite3_errmsg(db));return false;}
        std::string text(int i)const{auto s=sqlite3_column_text(p,i);return s?reinterpret_cast<const char*>(s):"";}
    };
    std::set<std::string> columns;
    {Query q(db,"PRAGMA table_info(frames)");while(q.next())columns.insert(q.text(1));}
    if(columns.empty())return false;
    capabilities={columns.contains("host_lower_ns"),columns.contains("interval_valid"),columns.contains("budget_boundary"),columns.contains("jank"),columns.contains("tool_jank")};
    const auto col=[&](const char*name,const char*fallback){return columns.contains(name)?std::string(name):std::string(fallback);};
    const auto lower=col("host_lower_ns","host_ns"),upper=col("host_upper_ns","host_ns");
    const std::string fields="SELECT host_ns,timestamp_ns,interval_ns,segment,"+col("condition_id","''")+","+lower+","+upper+","+
        col("interval_valid","0")+","+col("budget_boundary","0")+","+col("slow","NULL")+","+col("jank","NULL")+","+
        col("jank_evidence","NULL")+","+col("tool_jank","NULL")+","+col("tool_big_jank","NULL")+","+col("tool_jank_status","''")+","+
        col("tool_jank_prev3_sum_ns","NULL");
    const auto watermark=record.contains("persisted_watermark")?number(record.at("persisted_watermark"),"sequence"):static_cast<uint64_t>(INT64_MAX);
    const std::string frozen="sequence<="+std::to_string(watermark);
    std::string sql;
    if(window){
        // A batch includes uncertainty and the left extent of long successor intervals.
        // Restrict candidates before reading frames. Keep each segment's real predecessor.
        const auto& c=*window->cursor;
        const std::string predecessor=" FROM frames p WHERE p.segment=f.segment AND (p.timestamp_ns,p.rowid)<(f.timestamp_ns,f.rowid) AND p."+frozen+" ORDER BY p.timestamp_ns DESC,p.rowid DESC LIMIT 1)";
        sql=fields+",timestamp_ns-(SELECT p.timestamp_ns"+predecessor+",(SELECT p."+lower+predecessor+",f.rowid FROM frame_batches b INDEXED BY frame_batches_end CROSS JOIN frames f INDEXED BY frames_by_sequence WHERE f.sequence=b.sequence AND b."+frozen+
            " AND b.end_ns>="+dec(window->begin)+" AND b.end_ns<="+dec(window->end)+"+(SELECT COALESCE(MAX(end_ns-begin_ns),0) FROM frame_batches) AND b.begin_ns<="+dec(window->end)+
            " AND (f.host_ns,f.timestamp_ns,f.rowid)>("+dec(c.host)+","+dec(c.device)+","+dec(c.row)+") ORDER BY f.host_ns,f.timestamp_ns,f.rowid";
        // The span index bounds the end-time search even for an old fixed selection.
    }else{
        sql=fields+",timestamp_ns-previous_timestamp_ns,previous_frame_lower_ns FROM "
            "(SELECT *,rowid AS frame_row,LAG(timestamp_ns) OVER(PARTITION BY segment ORDER BY timestamp_ns,rowid) AS previous_timestamp_ns,LAG("+lower+") OVER(PARTITION BY segment ORDER BY timestamp_ns,rowid) AS previous_frame_lower_ns FROM frames WHERE "+frozen+") ORDER BY host_ns,timestamp_ns,frame_row";
    }
    if((record.contains("analysis_config")||record.contains("analysis_overrides"))&&!capabilities.validity)throw Error("analysis_source_unavailable","此旧记录缺少区间连续性标记，不能重算慢帧条件");
    FrameCursor local;
    auto& position=window?*window->cursor:local;
    auto& segments=position.segments;auto& conditions=position.conditions;
    Query q(db,sql);size_t scanned=0;
    while(q.next()){
        if(checkpoint&&++scanned%128==0)checkpoint();
        report::FrameFact f;
        auto number_at=[&](int i){return static_cast<uint64_t>(sqlite3_column_int64(q.p,i));};
        auto present=[&](int i){return sqlite3_column_type(q.p,i)!=SQLITE_NULL;};
        auto bit=[&](int i){return present(i)&&sqlite3_column_int(q.p,i)!=0;};
        f.host=number_at(0);f.device=number_at(1);f.interval=number_at(2);f.lower=number_at(5);f.upper=number_at(6);
        const auto segment=q.text(3),condition=q.text(4);
        if(!segments.contains(segment))segments[segment]=static_cast<uint32_t>(segments.size()+1);
        if(!conditions.contains(condition))conditions[condition]=static_cast<uint32_t>(conditions.size()+1);
        f.segment=segments.at(segment);f.condition=conditions.at(condition);
        const auto device_delta=sqlite3_column_int64(q.p,16);f.device_delta=device_delta>0?static_cast<uint64_t>(device_delta):0;f.prev3=number_at(15);
        f.flags=(present(2)?report::IntervalPresent:0)|(bit(7)?report::IntervalValid:0)|(bit(8)?report::BudgetBoundary:0);
        std::optional<bool> slow;if(present(9))slow=bit(9);
        auto reanalyze=[&](const json& config){
            auto fps=config.value("target_fps",json(nullptr));
            if(fps.is_number()&&fps.get<double>()>0&&config.value("update_expectation","unknown")!="on_demand"&&bit(7)&&!bit(8)&&f.device_delta)
                slow=f.device_delta>1500000000.0/fps.get<double>();
            else slow.reset();
        };
        if(record.contains("analysis_config"))reanalyze(record["analysis_config"]);
        if(record.contains("analysis_overrides"))for(const auto&config:record["analysis_overrides"]){auto begin=number(config,"from_host_ns"),end=number(config,"to_host_ns");
            if(f.upper>=begin&&f.lower<end){if(f.lower>=begin&&f.upper<end&&present(17)&&number_at(17)>=begin)reanalyze(config);else slow.reset();}
        }
        if(slow)f.flags|=report::SlowKnown|(*slow?report::Slow:0);
        bool classification_visible=true;
        if(present(11)){
            auto evidence=json::parse(q.text(11));
            if(evidence.value("population_valid",false))f.flags|=report::SystemPopulation;
            classification_visible=number(evidence,"classification_sequence")<=watermark;
        }
        if(classification_visible&&present(10))f.flags|=report::SystemKnown|(bit(10)?report::SystemJank:0);
        const auto status=q.text(14);
        if(bit(7)&&status!="not_applicable"&&status!="invalid_input")f.flags|=report::ToolApplicable;
        if(status=="classified")f.flags|=report::ToolClassified;
        if(present(12))f.flags|=report::JankKnown|(bit(12)?report::Jank:0);
        if(present(13))f.flags|=report::BigJankKnown|(bit(13)?report::BigJank:0);
        if(present(15))f.flags|=report::Prev3Known;
        if(window){position.host=f.host;position.device=f.device;position.row=number_at(18);}
        visitor(f);
    }
    return true;
}
}
