json Coordinator::conditions_payload(const json&p,uint64_t now)const{
 json value=session_.value("current_conditions",json{{"target_fps",session_.value("target_fps",json(nullptr))},{"update_expectation",session_.value("update_expectation","unknown")}});
 for(auto key:{"target_fps","update_expectation","graphics_preset","scene_occurrence_id"})if(p.contains(key))value[key]=p[key];
 validate_capture_conditions(value);
 const auto expectation=value.at("update_expectation").get<std::string>();
 if(!conditions_.empty()&&now<number(conditions_.back(),"host_time_ns")+100000000ULL)throw Error("condition_rate","场景条件变更过快，请稍后重试");
 auto previous=session_.value("current_conditions",json::object());bool budget_changed=previous.empty()||previous.value("target_fps",json(nullptr))!=value.at("target_fps")||previous.value("update_expectation","unknown")!=expectation;
 value["budget_revision"]=dec(number(previous,"budget_revision")+(budget_changed?1:0));value["budget_changed"]=budget_changed;
 value["condition_id"]=unique_id();value["host_time_ns"]=dec(now);return value;
}
void Coordinator::accept_conditions(const json&condition){
 conditions_.push_back(condition);while(conditions_.size()>256)conditions_.pop_front();session_["current_conditions"]=condition;
 session_["target_fps"]=condition.at("target_fps");session_["update_expectation"]=condition.at("update_expectation");
 session_["condition_revision"]=dec(number(session_,"condition_revision")+1);revision_++;
}
