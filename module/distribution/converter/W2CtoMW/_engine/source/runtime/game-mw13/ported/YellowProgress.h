#pragma once
#include "YellowProgressPolicy.h"
#include "YellowProgressStation.h"
#include "YellowRankingGeometry.h"
static float(__thiscall* yellowPathRemainingOriginal)(void*);
static YellowDrivingCursor yellowRaceProgressCursors[16];
static unsigned yellowRankingHash=0;
static std::vector<std::vector<std::vector<YellowRecoveryPoint>>> yellowRankingLegs;
static bool LoadYellowRanking(unsigned hash){
 if(yellowRankingHash==hash)return !yellowRankingLegs.empty();
 std::vector<std::vector<std::vector<YellowRecoveryPoint>>> legs;
 for(unsigned leg=0;leg<yellowRecoveryLegs.size();++leg){const auto& main=yellowRecoveryLegs[leg];if(main.size()<2)return false;
  std::vector<std::vector<YellowRecoveryPoint>> routes{main};
  if(leg<yellowLocalBranchLegs.size())for(const auto& alternative:yellowLocalBranchLegs[leg]){
   std::vector<YellowRecoveryPoint> ranked;if(!YellowRankingAlternative(main,alternative.points,alternative.start,alternative.end,ranked))return false;routes.push_back(std::move(ranked));}
  if(leg<yellowBranchLegs.size())for(const auto& alternative:yellowBranchLegs[leg]){
   std::vector<std::array<float,3>> points;for(const auto& q:alternative.road)points.push_back({q.p[0],q.p[1],q.p[2]});
   std::vector<YellowRecoveryPoint> ranked;if(!YellowRankingAlternative(main,points,0,unsigned(main.size()-1),ranked))return false;routes.push_back(std::move(ranked));}
  legs.push_back(std::move(routes));
 }
 yellowRankingLegs=std::move(legs);yellowRankingHash=hash;return true;
}
static void ResetYellowProgress(){for(auto& c:yellowRaceProgressCursors)c={};yellowRankingHash=0;yellowRankingLegs.clear();}
static bool YellowHumanProgressOwner(void* ai,void* nav,YellowDrivingOwner& result){
 if(*reinterpret_cast<unsigned*>(ai)!=0x8929F0)return false;
 auto primary=static_cast<BYTE*>(ai)-0x4C;
 if(*reinterpret_cast<unsigned*>(primary)!=0x892AD0||*reinterpret_cast<void**>(primary+0x70)!=nav||*reinterpret_cast<void**>(static_cast<BYTE*>(nav)+0x84)!=primary)return false;
 auto vehicle=*reinterpret_cast<BYTE**>(primary+0x48),sim=*reinterpret_cast<BYTE**>(primary+0x34);
 if(!vehicle||!sim||*reinterpret_cast<unsigned*>(vehicle)!=0x8AA828||*reinterpret_cast<unsigned*>(vehicle+0x94)!=0||*reinterpret_cast<void**>(vehicle+0x54)!=ai)return false;
 unsigned key=*reinterpret_cast<unsigned*>(sim+8);auto race=*reinterpret_cast<BYTE**>(0x91E000);
 if(!key||!race||*reinterpret_cast<unsigned*>(race+0x1960)!=1||!race[0x198A])return false;
 unsigned count=*reinterpret_cast<unsigned*>(race+0x1958);if(count>16)return false;
 for(unsigned slot=0;slot<count;++slot){auto info=race+0x18+slot*0x194;
  if(*reinterpret_cast<unsigned*>(info)!=key||info[0x21]||*reinterpret_cast<unsigned*>(info+0x1C))continue;
  auto body=*reinterpret_cast<BYTE**>(vehicle-0x34);if(!body)return false;
  auto matrix=*reinterpret_cast<BYTE***>(body+0x30);if(!matrix||!*matrix)return false;
  result={race,slot,key,*reinterpret_cast<int*>(info+0x2C),{}};memcpy(result.position,*matrix+0x10,12);
  for(float v:result.position)if(!std::isfinite(v)||fabs(v)>100000)return false;return true;
 }return false;
}
static bool YellowRaceProgressRemaining(void* ai,float& remaining){
 __try{
  if(!W2MW_IsWorldActiveV1()||!ai)return false;
  unsigned vt=*reinterpret_cast<unsigned*>(ai);bool human=vt==0x8929F0;
  if(!human&&vt!=0x892640)return false;
  auto nav=*reinterpret_cast<void**>(static_cast<BYTE*>(ai)+0x24);if(!nav)return false;
  YellowDrivingOwner owner{};
  if(!(human?YellowHumanProgressOwner(ai,nav,owner):YellowDrivingOwnerOf(nav,owner))||
     *reinterpret_cast<void**>(static_cast<BYTE*>(nav)+0x84)!=static_cast<BYTE*>(ai)-0x4C||
     *reinterpret_cast<unsigned*>(owner.race+0x1964)>2)return false; // QuickRace / Online / Career share this physical progress scale.
  if(!owner.race[0x1978]){yellowRaceProgressCursors[owner.slot]={};return false;}
  unsigned hash=EditorRouteCourseHash();if(!hash||!LoadYellowNavigation(hash)||!LoadYellowRecoveryRoute(hash)||owner.leg<0||unsigned(owner.leg)>=yellowRecoveryLegs.size())return false;
  auto info=owner.race+0x18+owner.slot*0x194;int lap=*reinterpret_cast<int*>(info+0x28);if(lap<0||lap>10)return false;
  float nativeLength=reinterpret_cast<float(__thiscall*)(void*,int,int)>(0x5DC720)(owner.race,owner.leg,lap);
  if(!LoadYellowRanking(hash)||unsigned(owner.leg)>=yellowRankingLegs.size())return false;
  const auto& routes=yellowRankingLegs[owner.leg];float graphLength=routes.front().back().station;
  auto& cursor=yellowRaceProgressCursors[owner.slot];
  if(cursor.nav!=nav||cursor.race!=owner.race||cursor.key!=owner.key||cursor.hash!=hash||cursor.leg!=owner.leg||cursor.lap!=lap||cursor.customStation<0){
   bool physicalCPBoundary=cursor.race==owner.race&&cursor.key==owner.key&&cursor.hash==hash&&cursor.leg>=0&&(cursor.leg!=owner.leg||cursor.lap!=lap);
   cursor={hash,owner.key,owner.race,nav,owner.leg,0,{}};memcpy(cursor.start,owner.position,12);
   float seed=0;
   {float original=yellowPathRemainingOriginal(ai);
    if(!physicalCPBoundary&&std::isfinite(original)&&nativeLength>.01f&&original>0&&original<=nativeLength)seed=graphLength*(1-original/nativeLength);
   }
   cursor.lap=lap;cursor.customStation=seed;
  }
  float station=0;unsigned selectedRoute=0;if(!YellowRankingProject(routes,owner.position,cursor.customStation,station,selectedRoute))return false;
  cursor.customStation=station;
  if(!YellowProgressDistance(graphLength,station,nativeLength,remaining))return false;
  static DWORD next[16]{};DWORD now=GetTickCount();if(now>=next[owner.slot]){next[owner.slot]=now+1000;
   Log("W2C_RACE_PROGRESS_DISTANCE racer=%u human=%u CP=%d remaining=%.2f station=%.2f graph_length=%.2f native_length=%.2f caller=005E94A8 common_human_AI_scale=1 selected_branch=%u physical_position=1",owner.slot,unsigned(human),owner.leg,remaining,station,graphLength,nativeLength,selectedRoute);}
  return true;
 }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
static float __fastcall YellowPathRemaining(void* ai,void*){
 float remaining=0;
 if(reinterpret_cast<uintptr_t>(_ReturnAddress())==0x5E94A8&&YellowRaceProgressRemaining(ai,remaining))return remaining;
 return yellowPathRemainingOriginal(ai);
}
static void InstallYellowProgress(){
 const BYTE entry[]={0x83,0xEC,0x38,0x56,0x8B,0xF1,0x8B,0x06,0x57};
 const BYTE caller[]={0x8B,0x4C,0x24,0x30,0x8B,0x11,0xFF,0x52,0x60};
 const BYTE length[]={0x8B,0x54,0x24,0x08,0x85,0xD2,0x8B,0x44,0x24,0x04};
 auto site=reinterpret_cast<void*>(0x4156F0);
 if(memcmp(site,entry,sizeof(entry))||memcmp(reinterpret_cast<void*>(0x5E949F),caller,sizeof(caller))||memcmp(reinterpret_cast<void*>(0x5DC720),length,sizeof(length))||*reinterpret_cast<unsigned*>(0x892A50)!=0x4156F0){Log("W2C_PROGRESS_DISTANCE_REFUSED ABI_guard");return;}
 if(MH_CreateHook(site,YellowPathRemaining,reinterpret_cast<void**>(&yellowPathRemainingOriginal))!=MH_OK)return;
 if(MH_EnableHook(site)!=MH_OK){MH_RemoveHook(site);return;}
 Log("W2C_PROGRESS_DISTANCE_ACTIVE native_GRacerInfo_caller=005E94A8 physical_CP_unchanged=1 driving_speed_unchanged=1 common_human_AI_scale=1");
}
