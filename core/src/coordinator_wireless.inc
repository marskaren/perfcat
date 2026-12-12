bool Coordinator::handle_wireless(const json&c,const std::string&name,const json&p,uint64_t now){
if(name=="cancel_wireless"){
 auto id=p.at("operation_id").get<std::string>();auto it=wireless_jobs_.find(id);if(it!=wireless_jobs_.end())*it->second=true;
 response(c,{{"cancel_requested",it!=wireless_jobs_.end()}});return true;
}
if(name=="battery_api_status"||name=="install_battery_api"||name=="discover_wireless_devices"||name=="pair_device"||name=="connect_device"||name=="disconnect_device"||name=="enable_wireless_tcp"){
 require_revision(c);
 if(operation_active()||start_target_pending_||!preparing_sources_.empty()||active(lifecycle_)||probe_command_||!wireless_jobs_.empty())throw Error("busy","请在测试和能力检查结束后管理无线连接");
 auto operation=p.at("operation_id").get<std::string>();if(operation.empty()||operation.size()>80)throw Error("invalid_operation","无线操作标识无效");
 auto cancel=std::make_shared<std::atomic_bool>(false);auto safe=c;safe["payload"].erase("pairing_code");
 async(safe,"wireless",[adb=adb_,apk=helper_path_.parent_path()/"perfcat-battery.apk",name,p,cancel]{if(name=="battery_api_status"||name=="install_battery_api")return adb.battery_api(p.at("serial"),apk,name=="install_battery_api",cancel);return adb.wireless(name,p,cancel);});wireless_jobs_[operation]=cancel;return true;
}
 return false;
}
