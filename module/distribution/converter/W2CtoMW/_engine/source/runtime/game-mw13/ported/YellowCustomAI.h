#pragma once
#include "YellowRecoveryRoute.h"
#include "YellowClearAim.h"
#include "../../../NFSMWNativeFreeRoamRacers/include/EncounterDirectionalTrail.h"
// W2C only replaces the source of NFRR's existing CustomAI direction trail.
// No player-follow mode, pace controller, respawn, or second traffic path.
static void ResetYellowRecovery(){}
static void ResetYellowTrail(){}
static bool YellowCustomStation(const YellowDrivingCursor& cursor,const float* p,float speed,float& station){
 if(!LoadYellowRecoveryRoute(cursor.hash)||cursor.leg<0||unsigned(cursor.leg)>=yellowRecoveryLegs.size())return false;
 const auto& route=YellowLegRoad(cursor,cursor.leg);const auto& guides=YellowLegGuides(cursor,cursor.leg);
 float lower=0;for(unsigned i=0;i<cursor.point;++i)lower=RecoveryGuideStation(route,guides[i].p,lower);
 float upper=std::min(route.back().station,RecoveryGuideStation(route,guides[cursor.point].p,lower)+160);
 const float prior=cursor.customStation;
 if(prior>=0){lower=std::max(lower,prior-15);upper=std::min(upper,prior+std::clamp(fabs(speed)*.5f+40,80.f,160.f));}
 else upper=std::min(upper,500.f);
 float best=1e30f;bool found=false;station=0;
 for(unsigned i=1;i<route.size();++i){const auto& a=route[i-1];const auto& b=route[i];
  if(b.station<lower||a.station>upper)continue;
  float square=0,dot=0;for(unsigned k=0;k<3;++k){float x=b.p[k]-a.p[k];square+=x*x;dot+=(p[k]-a.p[k])*x;}
  if(square<.001f)continue;float t=std::clamp(dot/square,0.f,1.f),s=a.station+t*(b.station-a.station);
  if(s<lower||s>upper)continue;float error=0,height=0;
  for(unsigned k=0;k<3;++k){float x=a.p[k]+t*(b.p[k]-a.p[k])-p[k];error+=x*x;if(k==1)height=fabs(x);}
  if(height>5||error>6400)continue;
  // At an intersection, retain the current branch's consecutive progress.
  // A later, nearby merge/loop is never a global nearest-road replacement.
  float score=std::sqrt(error)+std::max(0.f,s-(prior>=0?prior:lower))*.02f;
  if(score<best){best=score;station=s;found=true;}
 }
 if(found&&prior>=0)station=std::max(prior,station);return found;
}
static void AdvanceYellowRoadGuides(YellowDrivingCursor& cursor,const YellowDrivingOwner& owner){
 float station=0;if(!YellowCustomStation(cursor,owner.position,0,station))return;
 cursor.customStation=station;SyncYellowInternalGuides(cursor,station);
}
// Feed the original (unmodified) CustomAI a local ordered yellow trail.
// Subdivision only samples existing edges; it never adds or connects roads.
#include "YellowCustomGeometry.h"
#include "YellowForwardAimPolicy.h"
#include "YellowRacingLine.h"
struct YellowLineCache {
 YellowRacingLine plan;unsigned key=0,hash=0,generation=0;void* race=nullptr;int leg=-1,lap=-1;
 ULONGLONG plannedAt=0,nextLog=0;float preference=0,buildMs=0;unsigned builds=0,buildFailures=0,arcCommands=0,fallbackCommands=0;
};
static YellowLineCache yellowLineCaches[16];
static unsigned YellowCustomTarget(unsigned key,const float* p,const float* heading,float speed,float* target){
#ifdef W2MW_NATIVE_AI_COMPARISON
 return 0;
#endif
 if(!W2MW_IsWorldActiveV1()||!p||!heading||!target||!std::isfinite(speed))return 0;
 unsigned hash=EditorRouteCourseHash();if(!hash||!LoadYellowNavigation(hash)||!LoadYellowRecoveryRoute(hash))return 0;
 // Initialise from the native owner, without waiting for a road-query hook.
 auto race=*reinterpret_cast<BYTE**>(0x91E000);if(!race)return 0;
 for(unsigned slot=0;slot<16;++slot){
  if(slot>=*reinterpret_cast<unsigned*>(race+0x1958))break;
  if(*reinterpret_cast<unsigned*>(race+0x18+slot*0x194)!=key)continue;
  auto list=*reinterpret_cast<BYTE***>(0x92CD1C);unsigned count=*reinterpret_cast<unsigned*>(0x92CD24);if(!list||count>128)return 0;
  for(unsigned i=0;i<count;++i){auto vehicle=list[i];if(!vehicle||*reinterpret_cast<unsigned*>(vehicle)!=0x8AA828||*reinterpret_cast<unsigned*>(vehicle+0x94)!=3||*reinterpret_cast<unsigned*>(vehicle-0x78)!=key)continue;
   auto ai=*reinterpret_cast<BYTE**>(vehicle+0x54);if(!ai)return 0;auto nav=*reinterpret_cast<void**>(ai+0x24);
   YellowDrivingOwner owner{};if(!YellowDrivingOwnerOf(nav,owner)||owner.key!=key||owner.slot!=slot)return 0;
   auto& cursor=yellowDrivingCursors[slot];if(cursor.hash!=hash||cursor.key!=key||cursor.race!=race||cursor.nav!=nav){cursor={hash,key,race,nav,owner.leg,0,{}};memcpy(cursor.start,p,12);}
   AdvanceYellowDriving(cursor,owner);float station=0;if(!YellowCustomStation(cursor,p,speed,station))return 0;
   cursor.customStation=station;SyncYellowInternalGuides(cursor,station);
   const auto& current=YellowLegRoad(cursor,cursor.leg);std::vector<YellowRecoveryPoint> through;
   const bool nextCP=unsigned(cursor.leg+1)<yellowRecoveryLegs.size()&&YellowCustomThroughCP(current,YellowLegRoad(cursor,cursor.leg+1),station,through);
   float halfWidth=*reinterpret_cast<float*>(static_cast<BYTE*>(nav)+0x88);if(!std::isfinite(halfWidth))halfWidth=1;
   static float preferredSide[16]{};static unsigned preferredKey[16]{};static void* preferredRace[16]{};static int preferredLap[16]{},preferredLeg[16]{};
   float lane=0;
   for(unsigned j=1;j<current.size();++j){const auto& a=current[j-1];const auto& b=current[j];if(b.station<station)continue;
    float span=b.station-a.station,dx=b.p[0]-a.p[0],dz=b.p[2]-a.p[2],length=std::hypot(dx,dz);if(span<.001f||length<.01f)continue;
    float t=std::clamp((station-a.station)/span,0.f,1.f);
    lane=(-(p[0]-a.p[0]-t*dx)*dz+(p[2]-a.p[2]-t*dz)*dx)/length;break;
   }
   const float desiredLane=YellowReferenceLane(slot,lane);
   // Retain the selected passing side until geometry/traffic rejects it.
   // Previously 95% of that decision was discarded on the next frame,
   // before the car could move, repeatedly alternating avoidance directions.
   if(preferredKey[slot]!=key||preferredRace[slot]!=race||preferredLap[slot]!=cursor.lap||preferredLeg[slot]!=cursor.leg){
    preferredKey[slot]=key;preferredRace[slot]=race;preferredLap[slot]=cursor.lap;preferredLeg[slot]=cursor.leg;preferredSide[slot]=desiredLane;
   }
   const float preference=std::clamp(preferredSide[slot],-32.f,32.f);
   // Nearby native vehicle bodies, including traffic and the player, are
   // obstacles. They never become the route source or alter physical CPs.
   YellowTrafficPoint cars[128]{};unsigned carCount=0;
   for(unsigned j=0;j<count;++j){auto other=list[j];if(!other||other==vehicle||*reinterpret_cast<unsigned*>(other)!=0x8AA828)continue;
    auto body=*reinterpret_cast<BYTE**>(other-0x34);if(!body)continue;
    auto matrix=*reinterpret_cast<BYTE***>(body+0x30);if(!matrix||!*matrix)continue;
    auto q=reinterpret_cast<float*>(*matrix+0x10);float distance=0;bool finite=true;
    for(unsigned k=0;k<3;++k){finite&=std::isfinite(q[k]);float d=q[k]-p[k];distance+=d*d;}
    if(!finite||distance>10000||fabs(q[1]-p[1])>5)continue;memcpy(cars[carCount++].p,q,12);
   }
   BeginYellowBarrierQuery({p[0],p[1],p[2]});
   YellowForwardAimContext forward{nextCP?&through:&current,station,{p[0],p[1],p[2]}};
   // Build a continuous, supported corridor ahead, rather than repeatedly
   // translating a single point away from a wall. Keep one plan per racer;
   // revalidation of the actual turning arc still runs on each fresh command.
   auto& cache=yellowLineCaches[slot];const auto& road=nextCP?through:current;const ULONGLONG lineNow=GetTickCount64();
   if(cache.key!=key||cache.hash!=hash||cache.generation!=yellowBranchRaceGeneration||cache.race!=race||cache.leg!=cursor.leg||cache.lap!=cursor.lap){
    cache={};cache.key=key;cache.hash=hash;cache.generation=yellowBranchRaceGeneration;cache.race=race;cache.leg=cursor.leg;cache.lap=cursor.lap;cache.preference=desiredLane;
   }
   Vec3 reference;bool deviated=!YellowLineSample(cache.plan.points,station,reference)||std::hypot(p[0]-reference.x,p[2]-reference.z)>5;
   bool rebuilt=false;static ULONGLONG nextLineBuild=0;
   // Stagger racers instead of doing every lattice search on the same frame.
   if(!collision.nodes.empty()&&lineNow>=nextLineBuild&&(!cache.plannedAt||lineNow-cache.plannedAt>=(deviated?150u:500u))){
    LARGE_INTEGER begin,end,frequency;QueryPerformanceFrequency(&frequency);QueryPerformanceCounter(&begin);
    YellowRacingLine planned;rebuilt=YellowOptimizeLine(collision,road,station,p,heading,speed,halfWidth,cache.preference,&cache.plan,planned);
    if(rebuilt)cache.plan=std::move(planned);cache.plannedAt=lineNow;nextLineBuild=lineNow+50;++cache.builds;if(!rebuilt)++cache.buildFailures;
    QueryPerformanceCounter(&end);cache.buildMs=float(1000.0*(end.QuadPart-begin.QuadPart)/frequency.QuadPart);
   }
   float horizon=0;
   bool optimized=YellowRacingLineAim(collision,cache.plan,station,p,heading,speed,halfWidth,cars,carCount,target,horizon);
   if(optimized&&!YellowForwardAim({target[0],target[1],target[2]},&forward))optimized=false;
   if(optimized)++cache.arcCommands;else ++cache.fallbackCommands;
   if(lineNow>=cache.nextLog){cache.nextLog=lineNow+1000;
    Log("W2C_RACING_LINE racer=%u CP=%d optimized=%u rebuilt=%u nodes=%u horizon=%.2f plan_ms=%.3f builds=%u build_failures=%u arc_commands=%u fallback_commands=%u continuous_arc=1 native_speed=1",slot,owner.leg,unsigned(optimized),unsigned(rebuilt),unsigned(cache.plan.points.size()),horizon,cache.buildMs,cache.builds,cache.buildFailures,cache.arcCommands,cache.fallbackCommands);}
   // The old supported-corridor policy remains a fallback when the road has
   // no complete lattice, a nearby vehicle blocks the arc, or collision data
   // is unavailable. Do not let a rejected new aim leak into that fallback.
   if(!optimized&&!YellowOriginalCustomAim(road,station,p,heading,speed,target))return 0;
   auto clear=optimized?YellowClearAimResult{}:YellowClearAim(collision,p,target,halfWidth,preference,cars,carCount,YellowForwardAim,&forward);
   if(clear.adjusted)preferredSide[slot]=std::clamp(clear.lateral,-32.f,32.f);
   static DWORD wallNext[16]{};DWORD wallNow=GetTickCount();if(clear.blocked&&wallNow>=wallNext[slot]){wallNext[slot]=wallNow+1000;
    Log("W2C_LOCAL_CLEAR_AIM racer=%u CP=%d blocked=1 adjusted=%u lateral=%.2f horizon_fraction=%.2f same_ordered_route=1 native_collision=1",slot,owner.leg,unsigned(clear.adjusted),clear.lateral,clear.fraction);}
   // With no supported corridor, let native obstacle steering/braking handle
   // the obstruction. Never submit a known blocked or unsupported aim.
   if(!clear.available){
    // Retain the committed branch and offer a short reference. Switching
    // back to native road search here abandons shortcuts at their entrance.
    // The native collision/reverse/brake controller remains in control.
    if(!YellowRoadAim(current,station,8.f,target))return 0;
    auto shortClear=YellowClearAim(collision,p,target,halfWidth,lane,cars,carCount,YellowForwardAim,&forward);
    if(!shortClear.available)return 0;
   }
   static DWORD next[16]{};DWORD now=GetTickCount();if(now>=next[slot]){next[slot]=now+5000;
    Log("W2C_YELLOW_AIM racer=%u CP=%d station=%.2f CP_remaining=%.2f guidance_goal_CP=%d through_CP=%u position=%.2f,%.2f,%.2f aim=%.2f,%.2f,%.2f direction_owner=ordered_next_CP",slot,owner.leg,station,current.back().station-station,owner.leg+(nextCP?1:0),unsigned(nextCP),p[0],p[1],p[2],target[0],target[1],target[2]);}
   return 1;
  }return 0;
 }return 0;
}
#pragma comment(linker,"/EXPORT:W2MW_RaceCustomTargetV1=_W2MW_RaceCustomTargetV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_RaceCustomTargetV1(unsigned key,const float* p,const float* h,float speed,float* target){
 __try{return YellowCustomTarget(key,p,h,speed,target);}__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
