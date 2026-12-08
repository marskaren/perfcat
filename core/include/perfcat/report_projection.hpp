#pragma once
#include "report_dataset.hpp"
#include <set>

namespace perfcat::report {
class ProjectionTask {
    struct Point {uint64_t at{},run{};std::optional<double> value;std::string reason;};
    struct Cell {std::vector<Point> points;};
    struct State {uint64_t run{},last_at{},until{};bool held{};};
    struct Bucket {uint64_t count{},janks{},bigs{},covered{},jank_covered{},big_covered{},last{},context{};bool seen{},mixed{};};
    const Dataset&data_;
    Selection selection_;
    Ranges viewing_;
    std::set<std::string> ids_;
    std::map<std::string,std::map<std::pair<size_t,uint64_t>,Cell>> cells_;
    std::map<std::string,State> states_;
    std::map<uint64_t,Bucket> buckets_;
    std::vector<uint64_t> cuts_;
    std::vector<uint64_t> offsets_;
    uint64_t origin_{},total_{},previous_frame_{},previous_context_{};
    size_t cursor_events_{},cursor_frames_{},pixels_=1000;
    bool device_time_{},frame_source_{};
    std::function<void(const std::string&,uint64_t,std::optional<double>,const std::string&)> point_observer_;
    json index_header_;
    uint64_t viewing_duration_{};
    size_t index_packet_{},index_point_{};
    void point(const std::string&id,uint64_t at,std::optional<double>value,const std::string&reason="");
    void sample(const json&event);
    void frame(const FrameFact&frame);
public:
    ProjectionTask(const Dataset&data,const json&selection,const json&options);
    void observe_points(std::function<void(const std::string&,uint64_t,std::optional<double>,const std::string&)>observer){point_observer_=std::move(observer);}
    bool step(size_t budget=4096);
    json finish();
};
}
