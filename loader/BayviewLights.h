#pragma once

// Indexed once before starting the stream workers. Page preparation selects
// lights for each draw, including draws crossing a sector boundary.
static std::map<std::pair<int,int>,std::vector<unsigned>> bayviewLightCells;
static float bayviewLightReach=0;
static std::vector<unsigned> bayviewAreaLights;

static void LoadBayviewLights(){
 if(!zlAssemblyStore)return;
 const auto entry=zlAssemblyStore->bundle().find(51,"environment/bayview-lights");
 if(!entry)return;
 const auto bytes=zlAssemblyStore->read(zlAssemblyStore->find(51,"environment/bayview-lights"));
 using namespace w2v2disk;
 need(bytes.size()>=8 && r32(bytes,0)==0x324c4d57,"Bayview light header");
 const auto count=r32(bytes,4);
 need(count<=100000 && bytes.size()==8+count*sizeof(EnvironmentLight),"Bayview light extent");
 for(unsigned i=0;i<count;++i){
  EnvironmentLight l;memcpy(&l,bytes.data()+8+i*sizeof(l),sizeof(l));
  need(std::isfinite(l.position.x)&&std::isfinite(l.position.y)&&std::isfinite(l.position.z)&&
       std::isfinite(l.range)&&l.range>0&&std::isfinite(l.intensity),"Bayview light bounds");
  if(l.range>128)bayviewAreaLights.push_back(unsigned(envLights.size()));
  else{
   bayviewLightCells[{int(std::floor(l.position.x/64)),int(std::floor(l.position.y/64))}].push_back(unsigned(envLights.size()));
   bayviewLightReach=std::max(bayviewLightReach,l.range);
  }
  envLights.push_back(l);
 }
 Log("BAYVIEW_LIGHTS count=%u",count);
}

static void AssignBayviewLights(Vec3 lo,Vec3 hi,std::array<unsigned,8>& night){
 if(bayviewLightCells.empty()&&bayviewAreaLights.empty())return;
 const Vec3 mid{(lo.x+hi.x)*.5f,(lo.y+hi.y)*.5f,(lo.z+hi.z)*.5f};
 const int x0=int(std::floor((lo.x-bayviewLightReach)/64)),x1=int(std::floor((hi.x+bayviewLightReach)/64));
 const int y0=int(std::floor((lo.y-bayviewLightReach)/64)),y1=int(std::floor((hi.y+bayviewLightReach)/64));
 std::array<std::pair<float,unsigned>,8> nearest;
 nearest.fill({std::numeric_limits<float>::max(),~0u});
 auto consider=[&](unsigned id){
    const auto& l=envLights[id];
    const auto p=l.position;
    float dx=p.x-std::clamp(p.x,lo.x,hi.x),dy=p.y-std::clamp(p.y,lo.y,hi.y),dz=p.z-std::clamp(p.z,lo.z,hi.z);
    if(dx*dx+dy*dy+dz*dz>=l.range*l.range)return;
    dx=p.x-mid.x;dy=p.y-mid.y;dz=p.z-mid.z;
    const std::pair<float,unsigned> rank{(dx*dx+dy*dy+dz*dz)/(l.range*l.range),id};
    auto at=std::lower_bound(nearest.begin(),nearest.end(),rank);
    if(at!=nearest.end()){std::move_backward(at,nearest.end()-1,nearest.end());*at=rank;}
 };
 for(unsigned id:bayviewAreaLights)consider(id);
 for(int x=x0;x<=x1;++x){
  auto it=bayviewLightCells.lower_bound({x,y0});
  for(;it!=bayviewLightCells.end()&&it->first.first==x&&it->first.second<=y1;++it){
   for(unsigned id:it->second)consider(id);
  }
 }
 for(size_t i=0;i<nearest.size();++i)night[i]=nearest[i].second;
}
