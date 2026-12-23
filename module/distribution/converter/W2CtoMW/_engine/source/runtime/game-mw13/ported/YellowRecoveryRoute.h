#pragma once
struct YellowRecoveryPoint {float p[3];float station=0;};
static unsigned yellowRecoveryHash=0;
static std::vector<std::vector<YellowRecoveryPoint>> yellowRecoveryLegs;
static bool LoadYellowBranches(unsigned hash);
static bool LoadYellowRecoveryRoute(unsigned hash){
 if(yellowRecoveryHash==hash)return !yellowRecoveryLegs.empty();
 yellowRecoveryHash=hash;yellowRecoveryLegs.clear();
 char file[MAX_PATH];sprintf_s(file,"%sCourseOverrides\\%08X.ai-recovery.bin",root,hash);
 FILE* f=nullptr;fopen_s(&f,file,"rb");if(!f)return false;
 unsigned header[4]{};bool ok=fread(header,4,4,f)==4&&header[0]==0x43523257&&header[1]==1&&header[2]==hash&&header[3]==yellowNavLegs.size();
 std::vector<std::vector<YellowRecoveryPoint>> legs;
 if(ok)for(unsigned i=0;i<header[3];++i){unsigned n=0;if(fread(&n,4,1,f)!=1||n<2||n>8192){ok=false;break;}
  std::vector<YellowRecoveryPoint> points(n);for(unsigned j=0;j<n;++j){if(fread(points[j].p,4,3,f)!=3){ok=false;break;}
   for(auto x:points[j].p)if(!std::isfinite(x)||fabs(x)>100000)ok=false;
   if(j){float sum=0;for(unsigned k=0;k<3;++k){float d=points[j].p[k]-points[j-1].p[k];sum+=d*d;}points[j].station=points[j-1].station+sqrtf(sum);}
  }if(!ok)break;legs.push_back(std::move(points));
 }
 if(ok&&fgetc(f)!=EOF)ok=false;fclose(f);if(!ok)return false;
 yellowRecoveryLegs=std::move(legs);if(!LoadYellowBranches(hash)){yellowRecoveryLegs.clear();return false;}Log("YELLOW_AI_RECOVERY_ROUTE event=%08X legs=%u selected_roads_only=1",hash,unsigned(yellowRecoveryLegs.size()));return true;
}
#include "YellowBranches.h"
static float RecoveryGuideStation(const std::vector<YellowRecoveryPoint>& route,const float* p,float minimum){
 float best=1e30f,station=minimum;
 for(auto& v:route){if(v.station+.1f<minimum)continue;float sum=0;for(unsigned k=0;k<3;++k){float d=v.p[k]-p[k];sum+=d*d;}if(sum<best){best=sum;station=v.station;}}
 return station;
}
static void SyncYellowInternalGuides(YellowDrivingCursor& cursor,float station){
 if(!std::isfinite(station)||station<0||cursor.leg<0||unsigned(cursor.leg)>=yellowRecoveryLegs.size())return;
 auto& route=YellowLegRoad(cursor,cursor.leg);auto& guides=YellowLegGuides(cursor,cursor.leg);float lower=0;
 for(unsigned i=0;i<cursor.point;++i)lower=RecoveryGuideStation(route,guides[i].p,lower);
 while(cursor.point+1<guides.size()){float s=RecoveryGuideStation(route,guides[cursor.point].p,lower);if(!YellowInternalGuidePassed(s,station,false))break;lower=s;++cursor.point;}
}
static float YellowSpeedHorizon(float speed){return std::max(40.f,std::min(140.f,fabs(speed)*1.2f+20));}
#include "YellowRoadAim.h"
static bool SelectYellowRecoveryForward(const YellowDrivingCursor& cursor,const YellowDrivingOwner& owner,float* p,float* d,float* placedStation=nullptr){
 if(!LoadYellowRecoveryRoute(cursor.hash)||cursor.leg<0||unsigned(cursor.leg)>=yellowRecoveryLegs.size())return false;
 auto& route=YellowLegRoad(cursor,cursor.leg);auto& guides=YellowLegGuides(cursor,cursor.leg);
 float lower=0;for(unsigned i=0;i<cursor.point;++i)lower=RecoveryGuideStation(route,guides[i].p,lower);
 float upper=RecoveryGuideStation(route,guides[cursor.point].p,lower);
 float best=1e30f,current=lower;
 for(unsigned i=1;i<route.size();++i){auto& a=route[i-1];auto& b=route[i];if(b.station<lower||a.station>upper)continue;
  float square=0,dot=0;for(unsigned k=0;k<3;++k){float x=b.p[k]-a.p[k];square+=x*x;dot+=(owner.position[k]-a.p[k])*x;}
  if(square<.001f)continue;float t=std::max(0.f,std::min(1.f,dot/square));float s=a.station+(b.station-a.station)*t;if(s<lower||s>upper)continue;
  float error=0;for(unsigned k=0;k<3;++k){float x=a.p[k]+t*(b.p[k]-a.p[k])-owner.position[k];error+=x*x;}if(error<best){best=error;current=s;}
 }
 current=std::max(current,cursor.recoveryStation);
 const float cap=std::max(0.f,route.back().station-25);current=std::min(current,cap);
 const float target=std::min(current+100,cap);
 // Prefer an actual selected-road vertex, avoiding a chord across a bend.
 unsigned chosen=0;float delta=1e30f;
 for(unsigned i=1;i<route.size();++i){float s=route[i].station;if(s<=current+5||s>current+180||s>cap)continue;float difference=fabs(s-target);if(difference<delta){chosen=i;delta=difference;}}
 unsigned segment=chosen?chosen:1;float t=1;
 if(!chosen){while(segment+1<route.size()&&route[segment].station<target)++segment;float length=route[segment].station-route[segment-1].station;t=length>.001f?(target-route[segment-1].station)/length:0;}
 auto& a=route[segment-1];auto& b=route[segment];
 for(unsigned k=0;k<3;++k){p[k]=a.p[k]+t*(b.p[k]-a.p[k]);d[k]=b.p[k]-a.p[k];}
 float length=sqrtf(d[0]*d[0]+d[2]*d[2]);if(length<.01f)return false;d[0]/=length;d[1]=0;d[2]/=length;
 if(placedStation)*placedStation=a.station+t*(b.station-a.station);return true;
}
