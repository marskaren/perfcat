#pragma once
// A bounded envelope per metric and display bucket. Missing keys are another
// collector's schedule, whereas an explicit invalid observation opens a gap.
struct DisplayPoint { double x{}; std::optional<double> value; bool isolated{}; };
struct DisplayBucket {
  std::optional<DisplayPoint> low, high, last;
  bool gap{};
  double gap_time{};
  void add(double x, std::optional<double> value) {
    if(!value){gap=true;gap_time=x;return;}
    DisplayPoint p{x,value,false};
    if(!low||*value<*low->value)low=p;
    if(!high||*value>*high->value)high=p;
    last=p;
  }
  void flush(std::vector<DisplayPoint>& points) {
    std::vector<DisplayPoint> selected;
    if(low)selected.push_back(*low);
    if(high&&(!low||high->x!=low->x))selected.push_back(*high);
    if(last&&std::none_of(selected.begin(),selected.end(),[&](auto&p){return p.x==last->x;}))selected.push_back(*last);
    std::sort(selected.begin(),selected.end(),[](auto&a,auto&b){return a.x<b.x;});
    // A bucket containing a real gap never bridges it. Extrema stay visible as
    // isolated dots, so downsampling cannot fabricate continuity or hide peaks.
    if(gap)points.push_back({gap_time,std::nullopt,false});
    for(auto p:selected){p.isolated=gap;points.push_back(p);}
    if(gap)points.push_back({gap_time,std::nullopt,false});
    *this={};
  }
};
