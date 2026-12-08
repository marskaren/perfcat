#pragma once
// Fast streaming path for plain scalar frame rows. The pinned xlsxwriter
// constant-memory sheet owns the XML stream, dimensions and final ZIP. Any
// text needing Excel escaping or long-cell handling uses its standard writer.
void frame_row(lxw_worksheet*sheet,lxw_row_t row,sqlite3_stmt*query,const std::vector<int>&columns,bool boolean_text=false){
 std::array<std::string_view,24>values;bool plain=columns.size()<=values.size();
 for(size_t i=0;i<columns.size()&&plain;i++){
  const auto col=columns[i];auto bytes=sqlite3_column_text(query,col);values[i]=bytes?reinterpret_cast<const char*>(bytes):"";
  if(boolean_text&&sqlite3_column_type(query,col)!=SQLITE_NULL&&(col==4||col==8||col==9||col==11||col==13||col==14))values[i]=sqlite3_column_int(query,col)?"true":"false";
  if(values[i].size()>32767||values[i].find("_x")!=std::string_view::npos)plain=false;
  for(unsigned char c:values[i])if(c<=32||c>=127||c=='&'||c=='<'||c=='>'){plain=false;break;}
 }
 if(!plain){for(size_t i=0;i<columns.size();i++){const auto c=columns[i];auto bytes=sqlite3_column_text(query,c);std::string value=bytes?reinterpret_cast<const char*>(bytes):"";if(boolean_text&&sqlite3_column_type(query,c)!=SQLITE_NULL&&(c==4||c==8||c==9||c==11||c==13||c==14))value=sqlite3_column_int(query,c)?"true":"false";text(sheet,row,static_cast<lxw_col_t>(i),value);}return;}
 lxw_worksheet_write_single_row(sheet);
 const auto row_text=std::to_string(row+1);std::string xml;xml.reserve(2048);xml="<row r=\""+row_text+"\">";
 for(size_t i=0;i<columns.size();i++)if(!values[i].empty()){xml+="<c r=\"";xml+=char('A'+i);xml+=row_text;xml+="\" t=\"inlineStr\"><is><t>";xml+=values[i];xml+="</t></is></c>";}
 xml+="</row>";if(std::fwrite(xml.data(),1,xml.size(),sheet->optimize_tmpfile)!=xml.size())throw Error("xlsx_write","逐帧工作表写入失败");
 sheet->dim_rowmax=std::max(sheet->dim_rowmax,row);sheet->optimize_row->row_num=row;
}
