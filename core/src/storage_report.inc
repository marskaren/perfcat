std::shared_ptr<report::Dataset> Storage::report_dataset(const json&r,std::function<void()>checkpoint){
 try{return report::read_source(record_path(r)/"session.sqlite",r,checkpoint);}catch(const report::Failure&e){throw Error(e.code,e.what());}
}
json Storage::label_summary(const json&r,const json&selection,std::function<void()>checkpoint){
 try{
  auto data=report_dataset(r,checkpoint);report::AnalysisTask task(*data,selection);
  while(!task.step()){if(checkpoint)checkpoint();}if(checkpoint)checkpoint();return task.finish();
 }catch(const report::Failure&e){throw Error(e.code,e.what());}
}
