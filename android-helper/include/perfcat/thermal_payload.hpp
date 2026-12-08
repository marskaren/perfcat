#pragma once
#include "helper.hpp"
#include "../../../core/vendor/json.hpp"
namespace perfcat::helper {
inline std::string thermal_payload(const std::string& raw, Status status) {
    nlohmann::json payload={{"schema",1},{"thermal_dump_status",static_cast<int>(status)},{"original_bytes",raw.size()}};
    std::string kept;
    if(raw.size()<=28*1024)kept=raw;
    else if(status==Status::valid){
        bool inside=false, found=false, have_status=false;
        for(std::size_t pos=0;pos<raw.size();){
            auto end=raw.find('\n',pos);
            auto line=std::string_view(raw).substr(pos,end==raw.npos?raw.size()-pos:end-pos+1);
            auto key=line.substr(std::min(line.find_first_not_of(" \t"),line.size()));
            auto title=key.substr(0,key.find_last_not_of(" \t\r\n")+1);
            if(title=="Current temperatures from HAL:")inside=found=true;
            else if(title=="Current cooling devices from HAL:"||title=="Temperature static thresholds from HAL:"||
                    (key.data()==line.data()&&title.ends_with(':')&&!title.starts_with("Temperature{")))inside=false;
            bool status_line=key.starts_with("Thermal Status:");
            have_status|=status_line;
            if(inside||status_line)kept.append(line);
            pos+=line.size();
        }
        if(found||have_status)payload["dump_trimmed"]=true;
        else {kept.clear();payload["thermal_dump_status"]=static_cast<int>(Status::io_error);payload["reason"]="missing_thermal_section";}
    }
    payload["thermal_dump"]=std::move(kept);
    try { auto text=payload.dump();if(text.size()<=32768)return text; }
    catch(const nlohmann::json::type_error&){payload["thermal_dump"]="";payload["thermal_dump_status"]=static_cast<int>(Status::parse_error);payload["reason"]="thermal_dump_encoding";return payload.dump();}
    payload["thermal_dump"]="";payload["thermal_dump_status"]=static_cast<int>(Status::io_error);payload["reason"]="thermal_tlv_limit";
    return payload.dump();
}
}
