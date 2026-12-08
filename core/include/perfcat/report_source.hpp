#pragma once
#include "report_dataset.hpp"
#include "common.hpp"
#include <functional>
namespace perfcat::report {
std::shared_ptr<Dataset> read_source(const fs::path&database,const json&record,std::function<void()>checkpoint={});
}
