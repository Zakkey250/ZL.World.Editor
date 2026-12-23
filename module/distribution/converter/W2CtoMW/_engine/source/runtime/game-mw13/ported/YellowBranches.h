#pragma once
#include <map>
struct YellowBranchVariant {std::vector<YellowNavPoint> guides;std::vector<YellowRecoveryPoint> road;};
static std::vector<std::vector<YellowBranchVariant>> yellowBranchLegs;
#include "YellowBranchGraph.h"
static std::vector<std::vector<YellowLocalAlternative>> yellowLocalBranchLegs;
static bool LoadYellowBranches(unsigned hash){
 yellowBranchLegs.clear();yellowLocalBranchLegs.clear();char file[MAX_PATH];sprintf_s(file,"%sCourseOverrides\\%08X.ai-branches.bin",root,hash);
 FILE* f=nullptr;fopen_s(&f,file,"rb");if(!f)return GetFileAttributesA(file)==INVALID_FILE_ATTRIBUTES&&GetLastError()==ERROR_FILE_NOT_FOUND;
 unsigned h[4]{};bool ok=fread(h,4,4,f)==4&&h[0]==0x56423257&&(h[1]==1||h[1]==2||h[1]==3)&&h[2]==hash&&h[3]==yellowNavLegs.size();
 if(ok&&(h[1]==2||h[1]==3)){unsigned total=0;std::vector<std::vector<YellowLocalAlternative>> legs;
  for(unsigned leg=0;leg<h[3]&&ok;++leg){unsigned count=0;if(fread(&count,4,1,f)!=1||count>4096){ok=false;break;}
   std::vector<YellowLocalAlternative> routes;auto& main=yellowRecoveryLegs[leg];unsigned prior=0;
   for(unsigned i=0;i<count&&ok;++i){unsigned n[4]{};const unsigned fields=h[1]==3?4:3;
    if(fread(n,4,fields,f)!=fields||n[0]>=n[1]||n[1]>=main.size()||n[2]<2||n[2]>8192||(h[1]==3&&n[3]>1)||(i&&n[0]<prior)){ok=false;break;}
    total+=n[2];if(total>262144){ok=false;break;}prior=n[0];YellowLocalAlternative route;route.start=n[0];route.end=n[1];route.priority=h[1]==3?n[3]:0;route.points.resize(n[2]);
    for(auto& p:route.points){if(fread(p.data(),4,3,f)!=3){ok=false;break;}for(float x:p)if(!std::isfinite(x)||fabs(x)>100000)ok=false;}
    if(ok){float gap=0;for(unsigned k=0;k<3;++k){float a=route.points.front()[k]-main[route.start].p[k],b=route.points.back()[k]-main[route.end].p[k];gap+=a*a+b*b;}if(gap>.0001f)ok=false;}
    if(ok)routes.push_back(std::move(route));
   }if(ok)legs.push_back(std::move(routes));
  }
  if(ok&&fgetc(f)!=EOF)ok=false;fclose(f);if(!ok){Log("LOCAL_BRANCH_REFUSED_425 event=%08X invalid_payload=1",hash);return false;}
  unsigned rejected=0;for(unsigned leg=0;leg<legs.size();++leg){std::vector<std::array<float,3>> main;for(const auto& p:yellowRecoveryLegs[leg])main.push_back({p.p[0],p.p[1],p.p[2]});auto& options=legs[leg];auto end=std::remove_if(options.begin(),options.end(),[&](const auto& route){return !YellowForwardAlternative(main,route);});rejected+=unsigned(options.end()-end);options.erase(end,options.end());}
  Log("WEB_FORWARD_BRANCH_FILTER_428 event=%08X rejected_reverse_spurs=%u CP_order_preserved=1",hash,rejected);
  yellowLocalBranchLegs=std::move(legs);Log("LOCAL_BRANCH_GRAPH_425 event=%08X per_departure_choice=1 committed_until_merge=1 discouraged_weight=25pct",hash);return true;
 }
 unsigned totalPoints=0,totalGuides=0;std::vector<std::vector<YellowBranchVariant>> legs;
 if(ok)for(unsigned leg=0;leg<h[3];++leg){unsigned count=0;if(fread(&count,4,1,f)!=1||count>31){ok=false;break;}
  std::vector<YellowBranchVariant> variants;
  for(unsigned v=0;v<count&&ok;++v){unsigned n[2]{};
   if(fread(n,4,2,f)!=2||n[0]<1||n[0]>256||n[1]<2||n[1]>8192){ok=false;break;}
   totalGuides+=n[0];totalPoints+=n[1];if(totalGuides>65536||totalPoints>262144){ok=false;break;}
   YellowBranchVariant variant;variant.guides.resize(n[0]);variant.road.resize(n[1]);
   for(auto& g:variant.guides){if(fread(g.p,4,3,f)!=3||fread(g.d,4,3,f)!=3){ok=false;break;}
    for(float x:g.p)if(!std::isfinite(x)||fabs(x)>100000)ok=false;
    float norm=0;for(float x:g.d){if(!std::isfinite(x))ok=false;norm+=x*x;}if(norm<.9f||norm>1.1f)ok=false;}
   for(unsigned i=0;i<n[1]&&ok;++i){auto& p=variant.road[i];if(fread(p.p,4,3,f)!=3){ok=false;break;}
    for(float x:p.p)if(!std::isfinite(x)||fabs(x)>100000)ok=false;
    if(i){float sum=0;for(unsigned k=0;k<3;++k){float d=p.p[k]-variant.road[i-1].p[k];sum+=d*d;}p.station=variant.road[i-1].station+sqrtf(sum);}}
   if(ok){auto& main=yellowRecoveryLegs[leg];float gap=0;
    for(unsigned k=0;k<3;++k){float a=variant.road.front().p[k]-main.front().p[k],b=variant.road.back().p[k]-main.back().p[k],c=variant.guides.back().p[k]-main.back().p[k];gap+=a*a+b*b+c*c;}
    if(gap>.0001f||variant.road.back().station<.01f)ok=false;}
   if(ok)variants.push_back(std::move(variant));
  }if(!ok)break;legs.push_back(std::move(variants));
 }
 if(ok&&fgetc(f)!=EOF)ok=false;fclose(f);if(!ok){Log("ORANGE_BRANCH_REFUSED event=%08X invalid_payload=1",hash);return false;}
 yellowBranchLegs=std::move(legs);Log("ORANGE_BRANCH_CHOICES_V1 event=%08X per_racer_per_leg=1 physical_CP_unchanged=1",hash);return true;
}
static unsigned YellowSelectedBranch(const YellowDrivingCursor& c,int leg){
 if(leg<0||unsigned(leg)>=yellowBranchLegs.size())return 0;
 // Cache each decision for the race/lap/leg. A branch cannot change under
 // steering, collision avoidance or HUD queries before its main-road merge.
 static void* race=nullptr;static unsigned hash=0,seed=0,generation=~0u;static unsigned keys[16]{},laps[16]{},choices[16][258]{};
 if(race!=c.race||hash!=c.hash||generation!=yellowBranchRaceGeneration){race=c.race;hash=c.hash;generation=yellowBranchRaceGeneration;seed=GetTickCount()^generation;memset(keys,0,sizeof(keys));memset(choices,0xFF,sizeof(choices));}
 unsigned lap=0,slot=16;
 if(c.race){auto status=static_cast<BYTE*>(c.race);unsigned count=*reinterpret_cast<unsigned*>(status+0x1958);
  for(unsigned i=0;i<std::min(count,16u);++i)if(*reinterpret_cast<unsigned*>(status+0x18+i*0x194)==c.key){slot=i;lap=*reinterpret_cast<unsigned*>(status+0x18+i*0x194+0x28);break;}}
 if(slot>=16||leg>=258)return YellowBranchChoice(c.key,c.hash,unsigned(leg),unsigned(yellowBranchLegs[leg].size()));
 if(keys[slot]!=c.key||laps[slot]!=lap){keys[slot]=c.key;laps[slot]=lap;memset(choices[slot],0xFF,sizeof(choices[slot]));}
 auto& choice=choices[slot][leg];if(choice==~0u){choice=YellowBranchChoice(c.key,c.hash,unsigned(leg),unsigned(yellowBranchLegs[leg].size()),seed,lap);
  Log("WEB_BRANCH_COMMITTED_420 racer=%u lap=%u CP=%d choice=%u options=%u until_merge=1",slot,lap,leg,choice,unsigned(yellowBranchLegs[leg].size()+1));}
 return choice;
}
static const YellowBranchVariant& YellowLocalPlan(const YellowDrivingCursor& c,int leg){
 struct Cache {unsigned key=0,lap=~0u;std::map<int,YellowBranchVariant> plans;};
 static Cache caches[16];static void* race=nullptr;static unsigned hash=0,seed=0,generation=~0u;
 if(race!=c.race||hash!=c.hash||generation!=yellowBranchRaceGeneration){race=c.race;hash=c.hash;generation=yellowBranchRaceGeneration;seed=GetTickCount()^generation;for(auto& cache:caches){cache.key=0;cache.lap=~0u;cache.plans.clear();}}
 unsigned lap=0,slot=16;int physicalLeg=c.leg;
 if(c.race){auto status=static_cast<BYTE*>(c.race);unsigned count=*reinterpret_cast<unsigned*>(status+0x1958);
  for(unsigned i=0;i<std::min(count,16u);++i)if(*reinterpret_cast<unsigned*>(status+0x18+i*0x194)==c.key){slot=i;lap=*reinterpret_cast<unsigned*>(status+0x18+i*0x194+0x28);physicalLeg=*reinterpret_cast<int*>(status+0x18+i*0x194+0x2C);break;}}
 if(slot>=16){static YellowBranchVariant empty;return empty;}
 auto& cache=caches[slot];if(cache.key!=c.key||cache.lap!=lap){cache.key=c.key;cache.lap=lap;cache.plans.clear();}
 const int activeLeg=physicalLeg>=0?physicalLeg:leg;
 for(auto it=cache.plans.begin();it!=cache.plans.end();){if(it->first<activeLeg-1||it->first>activeLeg+1)it=cache.plans.erase(it);else ++it;}
 auto found=cache.plans.find(leg);if(found!=cache.plans.end())return found->second;
 std::vector<std::array<float,3>> main,points;for(auto& p:yellowRecoveryLegs[leg])main.push_back({p.p[0],p.p[1],p.p[2]});YellowBranchVariant plan;
 if(YellowComposeLocalBranches(main,yellowLocalBranchLegs[leg],c.key,c.hash,unsigned(leg),seed,lap,points)){
  for(unsigned i=0;i<points.size();++i){YellowRecoveryPoint p{};for(unsigned k=0;k<3;++k)p.p[k]=points[i][k];
   if(i){float sum=0;for(unsigned k=0;k<3;++k){float d=p.p[k]-plan.road.back().p[k];sum+=d*d;}p.station=plan.road.back().station+sqrtf(sum);}plan.road.push_back(p);
  }
  for(unsigned i=1;i<points.size();++i){YellowNavPoint g{};for(unsigned k=0;k<3;++k)g.p[k]=points[i][k];unsigned a=i,b=i+1;if(b==points.size()){a=i-1;b=i;}
   float dx=points[b][0]-points[a][0],dz=points[b][2]-points[a][2],norm=sqrtf(dx*dx+dz*dz);
   if(norm<.01f){plan.road.clear();plan.guides.clear();break;}g.d[0]=dx/norm;g.d[2]=dz/norm;plan.guides.push_back(g);
  }
 }
 Log("LOCAL_BRANCH_COMMITTED_425 racer=%u lap=%u CP=%d local_options=%u points=%u until_merge=1",slot,lap,leg,unsigned(yellowLocalBranchLegs[leg].size()),unsigned(plan.road.size()));
 return cache.plans.emplace(leg,std::move(plan)).first->second;
}
static const std::vector<YellowNavPoint>& YellowLegGuides(const YellowDrivingCursor& c,int leg){
 if(unsigned(leg)<yellowLocalBranchLegs.size()&&!yellowLocalBranchLegs[leg].empty()){const auto& plan=YellowLocalPlan(c,leg);if(!plan.guides.empty())return plan.guides;}
 unsigned choice=YellowSelectedBranch(c,leg);return choice?yellowBranchLegs[leg][choice-1].guides:yellowNavLegs[leg];
}
static const std::vector<YellowRecoveryPoint>& YellowLegRoad(const YellowDrivingCursor& c,int leg){
 if(unsigned(leg)<yellowLocalBranchLegs.size()&&!yellowLocalBranchLegs[leg].empty()){const auto& plan=YellowLocalPlan(c,leg);if(!plan.road.empty())return plan.road;}
 unsigned choice=YellowSelectedBranch(c,leg);return choice?yellowBranchLegs[leg][choice-1].road:yellowRecoveryLegs[leg];
}
