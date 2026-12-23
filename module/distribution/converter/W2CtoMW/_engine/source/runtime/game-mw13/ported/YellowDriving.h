#pragma once
#include "YellowDrivingPolicy.h"
// Keep native InitPath available; the CustomAI bridge alone supplies driving aims.
static bool(__thiscall* yellowPathInitOriginal)(void*,float*,float*,void*);
static bool yellowDrivingBusy=false;
extern "C" __declspec(dllexport) unsigned W2MW_IsWorldActiveV1();
struct YellowDrivingCursor {unsigned hash=0,key=0;void* race=nullptr;void* nav=nullptr;int leg=-1;unsigned point=0;float start[3]{};DWORD failedAt=0;unsigned recoveryPoint=~0u,recoveryAttempts=0;DWORD plannedAt=0;unsigned plannedPoint=~0u;int plannedGoal=-1;float recoveryStation=-1,customStation=-1;int lap=-1;};
static YellowDrivingCursor yellowDrivingCursors[16];
static unsigned yellowBranchRaceGeneration=0;
static const std::vector<YellowNavPoint>& YellowLegGuides(const YellowDrivingCursor&,int);
static void ResetYellowRecovery();
static void ResetYellowTrail();
static void ResetYellowProgress();
static void ResetYellowDriving(){++yellowBranchRaceGeneration;for(auto& c:yellowDrivingCursors)c={};ResetYellowRecovery();ResetYellowTrail();ResetYellowProgress();}
struct YellowDrivingOwner {BYTE* race;unsigned slot,key;int leg;float position[3];};
static bool YellowDrivingOwnerOf(void* self,YellowDrivingOwner& result){
 // Verified MW05 fields: WRoadNav path type / AI owner, AIVehicle owner,
 // vehicle and drive nav, ISimable handle, IVehicle native racer class.
 __try{
  auto nav=static_cast<BYTE*>(self);if(*reinterpret_cast<unsigned*>(nav+0x7C)!=2)return false;
  auto ai=*reinterpret_cast<BYTE**>(nav+0x84);if(!ai||*reinterpret_cast<void**>(ai+0x70)!=self)return false;
  auto vehicle=*reinterpret_cast<BYTE**>(ai+0x48),owner=*reinterpret_cast<BYTE**>(ai+0x34);
  if(!vehicle||!owner||*reinterpret_cast<unsigned*>(vehicle)!=0x8AA828||*reinterpret_cast<unsigned*>(vehicle+0x94)!=3)return false;
  unsigned key=*reinterpret_cast<unsigned*>(owner+8);auto race=*reinterpret_cast<BYTE**>(0x91E000);
  if(!key||!race||*reinterpret_cast<unsigned*>(race+0x1960)!=1||!race[0x198A])return false;
  unsigned count=*reinterpret_cast<unsigned*>(race+0x1958);if(count>16)return false;
  for(unsigned slot=0;slot<count;++slot){auto info=race+0x18+slot*0x194;
   if(*reinterpret_cast<unsigned*>(info)!=key||info[0x21]||*reinterpret_cast<unsigned*>(info+0x1C))continue;
   auto body=*reinterpret_cast<BYTE**>(vehicle-0x34);if(!body)return false;
   auto matrix=*reinterpret_cast<BYTE***>(body+0x30);if(!matrix||!*matrix)return false;
   result={race,slot,key,*reinterpret_cast<int*>(info+0x2C),{}};memcpy(result.position,*matrix+0x10,12);
   for(auto x:result.position)if(!std::isfinite(x)||fabs(x)>100000)return false;return true;
  }
  return false;
 }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
static void AdvanceYellowRoadGuides(YellowDrivingCursor&,const YellowDrivingOwner&);
static bool LoadYellowRecoveryRoute(unsigned hash);
static void AdvanceYellowDriving(YellowDrivingCursor& cursor,const YellowDrivingOwner& owner){
 if(!LoadYellowRecoveryRoute(cursor.hash))return;
 if(owner.leg<0||unsigned(owner.leg)>=yellowNavLegs.size())return;
 // Direct guidance suppresses native InitPath. Physical CP progress must still
 // initialise the next leg, independently of a new native road request.
 const int lap=*reinterpret_cast<int*>(owner.race+0x18+owner.slot*0x194+0x28);
 if(lap<0||lap>10)return;
 if(cursor.leg!=owner.leg||cursor.lap!=lap){const auto hash=cursor.hash;const auto nav=cursor.nav;
  cursor={hash,owner.key,owner.race,nav,owner.leg,0,{}};cursor.lap=lap;memcpy(cursor.start,owner.position,12);}
 auto& current=YellowLegGuides(cursor,cursor.leg);
 while(cursor.point+1<current.size()){
  const float* prior=cursor.point?current[cursor.point-1].p:(owner.leg?YellowLegGuides(cursor,owner.leg-1).back().p:cursor.start);
  if(!YellowPointPassed(owner.position,prior,current[cursor.point].p))break;++cursor.point;
 }
 AdvanceYellowRoadGuides(cursor,owner);
}
static void TickYellowDriving(){
#ifdef W2MW_NATIVE_AI_COMPARISON
 return;
#endif
 static DWORD last=0;DWORD now=GetTickCount();if(now-last<25)return;last=now;
 for(auto& cursor:yellowDrivingCursors){if(!cursor.nav)continue;YellowDrivingOwner owner{};
  if(!YellowDrivingOwnerOf(cursor.nav,owner)||owner.race!=cursor.race||owner.key!=cursor.key){cursor={};continue;}
  AdvanceYellowDriving(cursor,owner);
 }
}
#include "YellowCustomAI.h"
#include "YellowProgress.h"
#include "YellowCurvature.h"
static bool __fastcall YellowPathInit(void* self,void*,float* p,float* d,void* options){
 // NFRR's direct controller alone supplies the driving aim. Do not also
 // submit a composed yellow traffic path or run recovery/pace controllers.
 return yellowPathInitOriginal(self,p,d,options);
}
#pragma comment(linker,"/EXPORT:W2MW_RaceNavHookCompatibleV1=_W2MW_RaceNavHookCompatibleV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_RaceNavHookCompatibleV1(){
 __try{
  const BYTE guard[]={0x56,0x57,0x8B,0x3D,0xFC,0x38,0x9B,0x00};auto site=reinterpret_cast<BYTE*>(0x788F30);
  if(!yellowPathInitOriginal||site[0]!=0xE9||memcmp(reinterpret_cast<void*>(yellowPathInitOriginal),guard,sizeof(guard)))return 0;
  auto destination=site+5+*reinterpret_cast<int*>(site+1);
  return destination==reinterpret_cast<BYTE*>(YellowPathInit);
 }__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
static void InstallYellowDriving(){
#ifdef W2MW_NATIVE_AI_COMPARISON
 Log("NATIVE_AI_COMPARISON custom_target=0 custom_curvature=0 custom_progress=0 native_path=1 native_brakes=1 boost=0");return;
#endif
 const BYTE guard[]={0x56,0x57,0x8B,0x3D,0xFC,0x38,0x9B,0x00};auto site=reinterpret_cast<void*>(0x788F30);
 if(memcmp(site,guard,sizeof(guard))||MH_CreateHook(site,YellowPathInit,reinterpret_cast<void**>(&yellowPathInitOriginal))!=MH_OK||MH_EnableHook(site)!=MH_OK){Log("YELLOW_DRIVING_REFUSED native_InitPath_guard_or_hook");return;}
 Log("YELLOW_DRIVING_ACTIVE native_InitPath=00788F30 ordered_CP_legs=1 player_traffic_police_unchanged=1");
 Log("W2C_CUSTOM_YELLOW_ONLY original_NFRR_DirectionalTrail=1 ordered_branch_and_merge=1 custom_pace=0 player_trail=0 forced_recovery=0 composed_driving_path=0");
 Log("ORANGE_BRANCH_CHOICES_V1 per_racer_per_leg=1 GREEN_AUTHORED_GEOMETRY_V1 existing_segment_anchors=1");
 Log("WEB_REFERENCE_ROUTE_419 native_section_destinations=1 lane_freedom=1 nearby_vehicle_corridor=1 lookahead_metres=40_to_140 native_speed_and_obstacle_braking=1");
 InstallYellowProgress();
}
