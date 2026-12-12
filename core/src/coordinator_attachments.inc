bool Coordinator::handle_attachments(const json&c,const std::string&name,const json&p,uint64_t now){
if(name=="capture_screenshot"){
 if(lifecycle_!="recording"||stop_barrier_||session_.is_null()||c.at("session_id")!=session_["id"]||!attachments_)throw Error("screenshot_disabled","当前测试未启用截图或已结束");attachments_->request_screenshot();response(c,{{"queued",true}});return true;
}
if(name=="list_attachments"||name=="query_device_logs"||name=="get_attachment"){
 auto id=p.at("record_id").get<std::string>();if(record_maintenance_busy(id))throw Error("maintenance_busy","记录维护中");auto record=storage_.record(id);auto directory=storage_.record_path(record)/"attachments";
 async(c,name,[record,directory,p,name]{if(name=="list_attachments"){auto result=list_attachments(directory,p);if(record.value("lifecycle","")=="ended"&&result.value("status","")=="recording"){result["status"]="interrupted";result["events"].push_back({{"code","attachment_interrupted"},{"reason","附件采集曾中断，仅已登记文件具有冻结校验；未登记尾部可能不完整"}});}return result;}if(name=="get_attachment")return resolve_attachment(directory,p.at("attachment_id"));return query_device_logs(directory,p,number(record,"actual_start_host_ns"));});return true;
}
 return false;
}
