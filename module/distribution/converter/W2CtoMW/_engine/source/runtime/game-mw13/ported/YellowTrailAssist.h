#pragma once
#include "W2CRaceDirectionalTrail.h"
namespace yellowtrail= w2c_race_ai;
struct YellowTrailState {
 unsigned key=0;int leg=-1,mode=0,candidate=0;DWORD candidateAt=0;
 size_t recorded=0;yellowtrail::DirectionalTrail trail;float hint[3]{};DWORD hintedAt=0;
};
static std::vector<std::vector<yellowtrail::Point>> yellowPlayerTrail;
static YellowTrailState yellowTrailStates[16];
static void* yellowPlayerRace=nullptr;
static YellowDrivingCursor yellowPlayerCursor;
static int yellowPlayerLeg=-1;static float yellowPlayerPosition[3]{};
static void ResetYellowTrail(){yellowPlayerTrail.clear();yellowPlayerRace=nullptr;yellowPlayerLeg=-1;yellowPlayerCursor={};for(auto& s:yellowTrailStates)s={};}
static bool ReadYellowPlayer(float* p,int& leg,void*& raceOut,float* speed=nullptr){
 __try{
  if(!W2MW_IsWorldActiveV1())return false;
  auto frontend=*reinterpret_cast<BYTE**>(0x91CB20);if(!frontend||*reinterpret_cast<WORD*>(frontend+0x1E))return false;
  auto race=*reinterpret_cast<BYTE**>(0x91E000);if(!race||!race[0x198A]||!race[0x1978]||*reinterpret_cast<unsigned*>(race+0x1960)!=1)return false;
  auto list=*reinterpret_cast<BYTE***>(0x92CD1C);unsigned n=*reinterpret_cast<unsigned*>(0x92CD24);if(!list||n>128)return false;
  unsigned key=*reinterpret_cast<unsigned*>(race+0x18);
  for(unsigned i=0;i<n;++i){auto vehicle=list[i];if(!vehicle||*reinterpret_cast<unsigned*>(vehicle)!=0x8AA828||*reinterpret_cast<unsigned*>(vehicle+0x94)!=0||*reinterpret_cast<unsigned*>(vehicle-0x78)!=key)continue;
   auto body=*reinterpret_cast<BYTE**>(vehicle-0x34);if(!body)return false;auto matrix=*reinterpret_cast<BYTE***>(body+0x30);if(!matrix||!*matrix)return false;
   memcpy(p,*matrix+0x10,12);for(unsigned j=0;j<3;++j)if(!std::isfinite(p[j]))return false;
   leg=*reinterpret_cast<int*>(race+0x18+0x2C);raceOut=race;
   if(speed){*speed=fabs(*reinterpret_cast<float*>(vehicle+0x78));if(!std::isfinite(*speed))return false;}return true;
  }return false;
 }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
static void TickYellowPlayerTrail(){
 float p[3];int leg=-1;void* race=nullptr;if(!ReadYellowPlayer(p,leg,race))return;
 if(yellowPlayerRace!=race){ResetYellowTrail();yellowPlayerRace=race;}
 if(leg<0||unsigned(leg)>=yellowNavLegs.size())return;
 if(yellowPlayerTrail.size()!=yellowNavLegs.size())yellowPlayerTrail.resize(yellowNavLegs.size());
 yellowPlayerLeg=leg;memcpy(yellowPlayerPosition,p,12);auto& points=yellowPlayerTrail[leg];
 if(yellowPlayerCursor.leg!=leg){yellowPlayerCursor={};yellowPlayerCursor.leg=leg;memcpy(yellowPlayerCursor.start,p,12);}yellowPlayerCursor.hash=yellowNavHash;
 YellowDrivingOwner playerOwner{};playerOwner.leg=leg;memcpy(playerOwner.position,p,12);AdvanceYellowDriving(yellowPlayerCursor,playerOwner);
 yellowtrail::Point point{p[0],p[1],p[2]};
 if(!points.empty()){auto d=native_freeroam::battle::Sub(point,points.back());float distance=native_freeroam::battle::Length(d);if(distance<2)return;if(distance>80){points.clear();for(auto& s:yellowTrailStates)if(s.leg==leg)s={};}}
 if(points.size()<8192)points.push_back(point);
}
// Conservative same-leg progress: ordered guide corridor + height, never rank.
static bool YellowRouteStationWindow(const YellowDrivingCursor& cursor,const float* p,float& station,float future){
 if(!LoadYellowRecoveryRoute(cursor.hash)||cursor.leg<0||unsigned(cursor.leg)>=yellowRecoveryLegs.size())return false;
 auto& route=yellowRecoveryLegs[cursor.leg];auto& guides=yellowNavLegs[cursor.leg];float lower=0;
 for(unsigned i=0;i<cursor.point;++i)lower=RecoveryGuideStation(route,guides[i].p,lower);
 float upper=std::min(route.back().station,RecoveryGuideStation(route,guides[cursor.point].p,lower)+future),best=1e30f,second=1e30f,secondStation=0,bestHeight=0;station=lower;
 for(unsigned i=1;i<route.size();++i){auto& a=route[i-1];auto& b=route[i];if(b.station<lower||a.station>upper)continue;
  float square=0,dot=0;for(unsigned k=0;k<3;++k){float x=b.p[k]-a.p[k];square+=x*x;dot+=(p[k]-a.p[k])*x;}
  if(square<.001f)continue;float t=std::max(0.f,std::min(1.f,dot/square)),s=a.station+t*(b.station-a.station);if(s<lower||s>upper)continue;
  float error=0,height=0;for(unsigned k=0;k<3;++k){float x=a.p[k]+t*(b.p[k]-a.p[k])-p[k];error+=x*x;if(k==1)height=fabs(x);}
  if(error<best){second=best;secondStation=station;best=error;station=s;bestHeight=height;}else if(error<second){second=error;secondStation=s;}
 }
 return best<1600&&bestHeight<5&&!(second<=best+16&&fabs(secondStation-station)>60);
}
static bool YellowRouteStation(const YellowDrivingCursor& cursor,const float* p,float& station){return YellowRouteStationWindow(cursor,p,station,0);}
static void AdvanceYellowRoadGuides(YellowDrivingCursor& cursor,const YellowDrivingOwner& owner){
 float station=0;if(!YellowRouteStationWindow(cursor,owner.position,station,160))return;
 SyncYellowInternalGuides(cursor,station);
}
static int YellowLeadCandidate(const YellowDrivingCursor& cursor,const float* p){
 float player[3];int leg=-1;void* race=nullptr;if(!ReadYellowPlayer(player,leg,race)||race!=cursor.race)return 0;
 float a=0,b=0;auto pc=yellowPlayerCursor;pc.hash=cursor.hash;
 bool confident=cursor.leg==leg&&YellowRouteStation(cursor,p,a)&&YellowRouteStation(pc,player,b);
 return YellowLeaderCandidate(cursor.leg,leg,confident,a,b);
}
// Autonomous guidance and trail fallback share the authored, ordered road leg.
static unsigned YellowOrderedRouteTarget(unsigned key,const float* p,float speed,float* target){
 if(!W2MW_IsWorldActiveV1()||!p||!target||!std::isfinite(speed))return 0;
 for(auto& cursor:yellowDrivingCursors){if(!cursor.nav||cursor.key!=key)continue;
  YellowDrivingOwner owner{};if(!YellowDrivingOwnerOf(cursor.nav,owner))return 0;
  AdvanceYellowDriving(cursor,owner);float station=0;if(!YellowRouteStation(cursor,p,station))return 0;
  return YellowRoadAim(yellowRecoveryLegs[cursor.leg],station,YellowSpeedHorizon(speed),target)?1:0;
 }return 0;
}
#pragma comment(linker,"/EXPORT:W2MW_RacePaceV1=_W2MW_RacePaceV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_RacePaceV1(unsigned key,const float* p,float* gap,float* playerSpeed){
 __try{
  if(!p||!gap||!playerSpeed||!W2MW_IsWorldActiveV1())return 0;
  float player[3];int leg=-1;void* race=nullptr;if(!ReadYellowPlayer(player,leg,race,playerSpeed))return 0;
  for(auto& cursor:yellowDrivingCursors){if(!cursor.nav||cursor.key!=key||cursor.race!=race)continue;
   if(YellowLeadCandidate(cursor,p)!=1)return 0;
   float a=0,b=0;auto pc=yellowPlayerCursor;pc.hash=cursor.hash;
   if(!YellowRouteStation(cursor,p,a)||!YellowRouteStation(pc,player,b))return 0;
   if(cursor.leg==leg)*gap=b-a;
   else {if(cursor.leg>leg)return 0;*gap=yellowRecoveryLegs[cursor.leg].back().station-a+b;
    for(int i=cursor.leg+1;i<leg;++i)*gap+=yellowRecoveryLegs[i].back().station;}
   return std::isfinite(*gap)&&*gap>30;
  }return 0;
 }__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
#pragma comment(linker,"/EXPORT:W2MW_RaceRouteTargetV1=_W2MW_RaceRouteTargetV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_RaceRouteTargetV1(unsigned key,const float* p,float speed,float* target){
 __try{return YellowOrderedRouteTarget(key,p,speed,target);}__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
static unsigned YellowTrailTarget(unsigned key,const float* p,const float* forward,float speed,float* target){
 if(!W2MW_IsWorldActiveV1()||!p||!forward||!target||!std::isfinite(speed)||yellowPlayerLeg<0)return 0;
 float player[3];int playerLeg=-1;void* race=nullptr;if(!ReadYellowPlayer(player,playerLeg,race)||race!=yellowPlayerRace)return 0;
 for(unsigned slot=0;slot<16;++slot){auto& cursor=yellowDrivingCursors[slot];if(!cursor.nav||cursor.key!=key)continue;
  YellowDrivingOwner owner{};if(!YellowDrivingOwnerOf(cursor.nav,owner)||owner.race!=race)return 0;
  AdvanceYellowDriving(cursor,owner);
  auto& s=yellowTrailStates[slot];if(s.key!=key||s.leg!=owner.leg){s={};s.key=key;s.leg=owner.leg;}
  int candidate=YellowLeadCandidate(cursor,p);
  DWORD now=GetTickCount();if(s.candidate!=candidate){s.candidate=candidate;s.candidateAt=now;s.hintedAt=0;}
  if(!candidate||now-s.candidateAt<1500)return 0;
  if(s.mode!=candidate){s.mode=candidate;Log("W2C_TRAIL_MODE racer=%u CP=%d player_CP=%d mode=%s rank_unused=1",slot,owner.leg,playerLeg,candidate==1?"follow-player-trail":"autonomous-yellow");}
  if(candidate==2)return 2;
  if(unsigned(owner.leg)>=yellowPlayerTrail.size())return 0;auto& recorded=yellowPlayerTrail[owner.leg];
  if(s.recorded>recorded.size()){s.trail.Reset();s.recorded=0;}
  for(;s.recorded<recorded.size();++s.recorded){auto point=recorded[s.recorded];auto h=s.recorded?native_freeroam::battle::Sub(point,recorded[s.recorded-1]):yellowtrail::Point{forward[0],forward[1],forward[2]};s.trail.Record(point,h);}
  if(recorded.size()<2)return 0;
  if(s.hintedAt&&now-s.hintedAt<25){memcpy(target,s.hint,12);return 1;}
  auto hint=s.trail.Select({p[0],p[1],p[2]},speed,{forward[0],forward[1],forward[2]});if(!hint.valid)return 0;
  // Both positions must belong to the current ordered guide corridor.
  // Reject a nearby crossing, a passed point, or an aim beyond the pending CP.
  const float aim[]={hint.position.x,hint.position.y,hint.position.z};float currentStation=0,targetStation=0;
  if(!YellowRouteStation(cursor,p,currentStation)||!YellowRouteStationWindow(cursor,aim,targetStation,160)||targetStation<currentStation+5||targetStation>currentStation+160)return 0;
  s.hint[0]=hint.position.x;s.hint[1]=hint.position.y;s.hint[2]=hint.position.z;s.hintedAt=now;memcpy(target,s.hint,12);return 1;
 }
 return 0;
}
#pragma comment(linker,"/EXPORT:W2MW_RaceTrailTargetV1=_W2MW_RaceTrailTargetV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_RaceTrailTargetV1(unsigned key,const float* p,const float* forward,float speed,float* target){
 __try{return YellowTrailTarget(key,p,forward,speed,target);}__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
