// Fixed buckets can be reused across moving viewports. A newly closed interval
// invalidates every intersecting block, however old its beginning is. No 3 s
// expiry is applied to correction eligibility. The cache is derived, bounded,
// and tied to one immutable raw-data watermark at a time.
struct FrameBucketCache {
 struct Point{std::string id;uint64_t at;std::optional<double>value;};
 struct Block{std::vector<Point>points;std::set<std::string>handled;uint64_t used=0;};
 std::string identity;uint64_t sequence=0,tick=0;std::map<uint64_t,Block>blocks;
};
static std::set<std::string> cached_frame_buckets(FrameBucketCache&cache,sqlite3*db,const std::string&identity,
 uint64_t origin,uint64_t from,uint64_t to,uint64_t sequence,const std::vector<std::string>&ids,
 const std::function<void(const std::string&,uint64_t,std::optional<double>)>&emit,const std::function<void()>&checkpoint,bool device_time){
 constexpr uint64_t second=1000000000ULL,block_ns=30*second;
 std::vector<std::string>wanted;for(auto&id:ids)if(id=="fps"||id=="tool_jank"||id=="tool_big_jank")wanted.push_back(id);
 if(wanted.empty()||to<=from)return {};
 if(cache.identity!=identity||sequence<cache.sequence){cache={};cache.identity=identity;}
 if(sequence>cache.sequence&&!cache.blocks.empty()){
  std::set<uint64_t>dirty;bool schema_valid=false;
  // The first persisted interval changes an FPS-only legacy fallback into a
  // closed-frame projection for the entire record, including earlier blocks.
  for(const auto&[block,value]:cache.blocks)if(value.handled.empty()){for(const auto&entry:cache.blocks)dirty.insert(entry.first);break;}
  {Stmt schema(db,"PRAGMA table_info(frames)");while(schema.step()==SQLITE_ROW)if(schema.str(1)=="interval_valid")schema_valid=true;}
  if(schema_valid){
   Stmt added(db,"SELECT host_ns,interval_ns,interval_valid FROM frames WHERE sequence>?1 AND sequence<=?2");added.bind(1,static_cast<int64_t>(cache.sequence));added.bind(2,static_cast<int64_t>(std::min<uint64_t>(sequence,INT64_MAX)));
   size_t count=0;while(added.step()==SQLITE_ROW){if(checkpoint&&++count%128==0)checkpoint();auto at=static_cast<uint64_t>(sqlite3_column_int64(added.p,0)),delta=static_cast<uint64_t>(sqlite3_column_int64(added.p,1));auto begin=sqlite3_column_int(added.p,2)==1&&delta<=at?at-delta:at;
    if(at<origin)continue;auto first=(std::max(begin,origin)-origin)/block_ns,last=(at-origin)/block_ns;
    for(auto it=cache.blocks.lower_bound(first);it!=cache.blocks.end()&&it->first<=last;++it)dirty.insert(it->first);
   }
  }else for(const auto&[block,value]:cache.blocks)dirty.insert(block);
  for(auto block:dirty)cache.blocks.erase(block);
 }
 cache.sequence=sequence;
 std::set<std::string>handled;
 auto first=(from-origin)/block_ns,last=(to-1-origin)/block_ns;
 for(auto block=first;block<=last;++block){
  if(checkpoint)checkpoint();auto it=cache.blocks.find(block);
  if(it==cache.blocks.end()){
   FrameBucketCache::Block value;
   value.handled=project_frames(db,origin,origin+block*block_ns,origin+(block+1)*block_ns,sequence,{"fps","tool_jank","tool_big_jank"},[&](const std::string&id,uint64_t at,std::optional<double>v){value.points.push_back({id,at,v});},checkpoint,device_time);
   if(cache.blocks.size()>=64){auto oldest=std::min_element(cache.blocks.begin(),cache.blocks.end(),[](const auto&a,const auto&b){return a.second.used<b.second.used;});cache.blocks.erase(oldest);}
   it=cache.blocks.emplace(block,std::move(value)).first;
  }
  it->second.used=++cache.tick;
  for(auto&id:wanted)if(it->second.handled.contains(id))handled.insert(id);
  for(const auto&p:it->second.points)if(p.at>=second&&p.at-second>=from&&p.at<=to&&std::find(wanted.begin(),wanted.end(),p.id)!=wanted.end())emit(p.id,p.at,p.value);
 }
 return handled;
}
