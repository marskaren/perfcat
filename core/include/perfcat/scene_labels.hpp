#pragma once
#include "common.hpp"
#include <array>
#include <algorithm>
#include <cctype>

namespace perfcat {
inline constexpr std::array<const char*,8> label_colors={
 "#5B8DEF","#36A58D","#AA78CE","#DBA341",
 "#D47C91","#48A2B8","#9A9F49","#A4856F"
};
inline std::string default_label_color(size_t ordinal){return label_colors[(std::max<size_t>(1,ordinal)-1)%label_colors.size()];}
inline bool valid_label_color(const std::string&color){
 return color.size()==7&&color[0]=='#'&&std::all_of(color.begin()+1,color.end(),[](unsigned char c){return std::isxdigit(c)!=0;});
}
inline std::string label_color(const json&label,size_t ordinal=1){
 auto color=label.value("color",default_label_color(ordinal));return valid_label_color(color)?color:default_label_color(ordinal);
}
inline std::string validate_label_name(std::string value){
 auto begin=value.find_first_not_of(" \t\r\n"),end=value.find_last_not_of(" \t\r\n");
 if(begin==std::string::npos)throw Error("label_name","Label 名称不能为空");
 value=value.substr(begin,end-begin+1);
 auto length=std::count_if(value.begin(),value.end(),[](unsigned char c){return (c&0xc0)!=0x80;});
 if(length>50||std::any_of(value.begin(),value.end(),[](unsigned char c){return c<32||c==127;}))throw Error("label_name","Label 名称最多50个字符，且不能包含控制字符");
 return value;
}
}
