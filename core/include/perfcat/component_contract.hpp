#pragma once
#include "process.hpp"
namespace perfcat {
inline constexpr const char* component_contract="perfcat-start-operation-v5";
inline void verify_worker_contract(const fs::path&worker){
 auto result=run_process(worker,{"--component-contract"},1500,256);
 if(result.timed_out||result.exit_code!=0||result.out!=component_contract)throw Error("component_mismatch","Core 与报告/归档组件版本不一致，请使用同一构建中的完整程序目录");
}
}
