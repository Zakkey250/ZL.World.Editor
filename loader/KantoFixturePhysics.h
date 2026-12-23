#pragma once

static bool WorldFixture(const NativeProp& p){
 return stockKantoWorldFixtures&&p.id>=kantoFixtureFirst&&p.id-kantoFixtureFirst<kantoFixtureCount;
}

using KantoCell=std::pair<int,int>;
static std::map<KantoCell,std::vector<NativeProp*>> kantoFixtureBins;

static int KantoCellCoordinate(float value){return int(std::floor(value/80.f));}

static KantoCell KantoPlacementCell(const NativeProp& p){
 return {KantoCellCoordinate(*reinterpret_cast<const float*>(p.record+24)),
         KantoCellCoordinate(-*reinterpret_cast<const float*>(p.record+16))};
}

static bool KantoBodyPlacement(const D3DMATRIX& pose,std::array<float,7>& placement){
 for(const auto& row:pose.m)for(float v:row)if(!std::isfinite(v))return false;
 if(std::max({std::abs(pose._41),std::abs(pose._42),std::abs(pose._43)})>30000.f)return false;
 const float diagonal[]={pose._11,pose._22,pose._33};
 const unsigned i=unsigned(std::max_element(diagonal,diagonal+3)-diagonal);
 const unsigned j=(i+1)%3,k=(i+2)%3;
 const float trace=diagonal[0]+diagonal[1]+diagonal[2];
 if(trace>0.f){
  const float s=2.f*std::sqrt(trace+1.f);
  placement={(pose._23-pose._32)/s,(pose._31-pose._13)/s,(pose._12-pose._21)/s,
             .25f*s,pose._41,pose._42,pose._43};
 }else{
  const float s=2.f*std::sqrt(1.f+diagonal[i]-diagonal[j]-diagonal[k]);
  if(s<.001f)return false;
  placement[i]=.25f*s;
  placement[j]=(pose.m[i][j]+pose.m[j][i])/s;
  placement[k]=(pose.m[i][k]+pose.m[k][i])/s;
  placement[3]=(pose.m[j][k]-pose.m[k][j])/s;
  placement[4]=pose._41;placement[5]=pose._42;placement[6]=pose._43;
 }
 float norm=0.f;
 for(unsigned n=0;n<4;++n)norm+=placement[n]*placement[n];
 if(!std::isfinite(norm)||norm<.25f||norm>4.f)return false;
 norm=1.f/std::sqrt(norm);
 for(unsigned n=0;n<4;++n)placement[n]*=norm;
 return true;
}

static void ReindexKantoPlacement(NativeProp& p,const std::array<float,7>& pose){
 const auto old=KantoPlacementCell(p);
 memcpy(p.record,pose.data(),28);
 const auto moved=KantoPlacementCell(p);
 if(old==moved||kantoFixtureBins.empty())return;
 auto it=kantoFixtureBins.find(old);
 if(it!=kantoFixtureBins.end()){
  std::erase(it->second,&p);
  if(it->second.empty())kantoFixtureBins.erase(it);
 }
 kantoFixtureBins[moved].push_back(&p);
}

static unsigned QueueKantoWorldFixtures(){
 if(kantoFixtureBins.empty()){
  for(auto& p:nativeProps){
   if(!WorldFixture(*p))continue;
   kantoFixtureBins[KantoPlacementCell(*p)].push_back(p.get());
  }
  Log("KANTO_FIXTURES_SPATIAL cells=%u instances=%u",unsigned(kantoFixtureBins.size()),kantoFixtureCount);
 }
 const auto x=KantoCellCoordinate(cameraPosition.x),y=KantoCellCoordinate(cameraPosition.y);
 std::vector<std::pair<float,NativeProp*>> candidates;
 for(int j=-2;j<=2;++j)for(int i=-2;i<=2;++i){
  const auto bin=kantoFixtureBins.find({x+i,y+j});
  if(bin==kantoFixtureBins.end())continue;
  for(auto* p:bin->second){
   if(p->spawner||p->refused)continue;
   const float distance=PropDistance(*p);
   if(distance<110.f*110.f)candidates.emplace_back(distance,p);
  }
 }
 std::sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){
  return a.first==b.first?a.second->id<b.second->id:a.first<b.first;
 });
 for(const auto& candidate:candidates)propSpawnQueue.push_back(candidate.second);
 return unsigned(candidates.size());
}
