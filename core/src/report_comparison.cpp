#include "perfcat/report_comparison.hpp"
#include "perfcat/comparison.hpp"
#include "perfcat/components.hpp"
#include "perfcat/report_conditions.hpp"

namespace perfcat::report {
json compare(const json&left,const json&right,const json&options){
    auto a=left,b=right;
    for(auto* result:{&a,&b}){
        auto&record=(*result)["record"];record["selected_metrics"]=summary_metric_ids(result->at("summary"),record.at("selected_metrics").get<std::vector<std::string>>());
        if(result->contains("condition_distribution"))for(const auto&key:condition_fields){std::set<json>values;for(const auto&part:result->at("condition_distribution"))values.insert(part.at("conditions").value(key,json(nullptr)));record["comparison_conditions"][key]=values.size()==1?*values.begin():json(nullptr);}
        for(auto&[id,metric]:(*result)["summary"]["metrics"].items()){
            const auto parent=component_parent(id);if(parent.empty())continue;
            // Adapter component IDs identify semantics, never prove physical
            // equivalence between different devices or legacy free-text IDs.
            metric["semantics"]="component:"+id;
            metric["measurement_scope"]=parent=="cpu_frequency"?"physical_cpu_core":network_rate(id)?"device_network_uplinks":parent=="system_network"?"physical_network_interface":"battery_sensor";
        }
    }
    auto result=compare_records(a,b,options);
    for(auto&row:result["metrics"]){
        const auto id=row.at("metric_id").get<std::string>(),parent=component_parent(id);
        if(parent.empty())continue;
        const auto at=a.at("record").value("target",json::object()),bt=b.at("record").value("target",json::object());
        const auto as=at.value("serial",std::string()),bs=bt.value("serial",std::string());
        if(as.empty()||bs.empty()||as!=bs||id.find(".legacy.")!=std::string::npos){
            row["level"]="incompatible";row["delta"]=nullptr;row["relative_delta"]=nullptr;row["threshold_result"]=nullptr;
            row["reasons"].push_back("分项物理身份不同或未经验证，编号相同不能证明同一核心、接口或传感器");
            row["reason"]=row.at("reason").get<std::string>()+"；分项物理身份不同或未知";
        }
        auto unit=row.value("unit",std::string());if(id.find("temperature")!=std::string::npos||unit=="°C"||unit=="℃")row["relative_delta"]=nullptr;
    }
    const bool same=left.at("record_ref")==right.at("record_ref");
    const auto overlap=same?intersection(decode_ranges(left.at("ranges")),decode_ranges(right.at("ranges"))):Ranges{};
    result["shared_time_ns"]=std::to_string(duration(overlap));result["shared_ranges"]=encode(overlap);
    result["a_selection_hash"]=left.at("selection_hash");result["b_selection_hash"]=right.at("selection_hash");
    result["a_ranges"]=left.at("ranges");result["b_ranges"]=right.at("ranges");
    result["direction"]="B-A";result["report_comparison_version"]="label-comparison-v1";
    result["condition_distribution"]={{"a",left.value("condition_distribution",json::array())},{"b",right.value("condition_distribution",json::array())}};
    if(same&&duration(overlap))result["notice"]=result.at("notice").get<std::string>()+"；两侧含共享时间，不是独立重复试验";
    return result;
}
}
