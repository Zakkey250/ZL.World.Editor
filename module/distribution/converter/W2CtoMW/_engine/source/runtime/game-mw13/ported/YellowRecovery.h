#pragma once
#include "YellowRecoveryRoute.h"
struct YellowRecoveryWatch {
 void* race=nullptr;unsigned key=0;int leg=-1;unsigned point=0;
 DWORD last=0,cooldown=0;float age=0,slow=0,anchor[3]{},furthest=-1,reverse=0,progress=-1,stagnant=0;
};
static YellowRecoveryWatch yellowRecoveryWatches[16];
static void ResetYellowRecovery(){for(auto& w:yellowRecoveryWatches)w={};}
static int YellowLeadCandidate(const YellowDrivingCursor&,const float*);
static bool YellowRouteStation(const YellowDrivingCursor&,const float*,float&);
static void TickYellowRecovery(YellowDrivingCursor& cursor,const YellowDrivingOwner& owner,DWORD now){
 __try{
  auto& w=yellowRecoveryWatches[owner.slot];
  auto frontend=*reinterpret_cast<BYTE**>(0x91CB20);
  if(!W2MW_IsWorldActiveV1()){w={};return;}
  if(!frontend||*reinterpret_cast<WORD*>(frontend+0x1E)){w.age=w.slow=w.reverse=w.stagnant=0;w.last=now;return;}
  auto ai=*reinterpret_cast<BYTE**>(static_cast<BYTE*>(cursor.nav)+0x84);
  auto vehicle=*reinterpret_cast<BYTE**>(ai+0x48);
  float speed=*reinterpret_cast<float*>(vehicle+0x78);if(!std::isfinite(speed)){w={};return;}
  if(w.race!=owner.race||w.key!=owner.key||w.leg!=owner.leg||w.point!=cursor.point){
   DWORD cooldown=w.cooldown;w={owner.race,owner.key,owner.leg,cursor.point,now,cooldown};memcpy(w.anchor,owner.position,12);return;
  }
  float dt=std::min(float(now-w.last)/1000,.1f);w.last=now;
  float station=0;bool confident=YellowRouteStation(cursor,owner.position,station);
  static DWORD nextEvidence[16]{};
  if(now>=nextEvidence[owner.slot]){nextEvidence[owner.slot]=now+5000;
   auto nav=static_cast<BYTE*>(cursor.nav);auto navPosition=reinterpret_cast<float*>(nav+0x98);
   float x=navPosition[0]-owner.position[0],y=navPosition[1]-owner.position[1],z=navPosition[2]-owner.position[2];
   Log("W2C_AI_BENCH racer=%u CP=%d guide=%u speed=%.2f native_request=%.2f station=%.2f projected=%u nav_gap=%.2f road_occlusion=%d avoid_occlusion=%d curvature=%.5f recoveries=%u",owner.slot,owner.leg,cursor.point,speed,*reinterpret_cast<float*>(ai+0x84),station,confident,sqrtf(x*x+y*y+z*z),*reinterpret_cast<int*>(nav+0x58),*reinterpret_cast<int*>(nav+0x5C),*reinterpret_cast<float*>(nav+0x94),cursor.recoveryAttempts);
  }
  if(w.cooldown&&now-w.cooldown<10000){w.age=w.slow=w.reverse=w.stagnant=0;return;}
  if(confident)w.furthest=std::max(w.furthest,station);
  if(confident&&(w.progress<0||station>w.progress+30)){w.progress=station;w.stagnant=0;}else w.stagnant+=dt;
  bool reversing=YellowWrongWayProgress(confident,w.furthest,station);w.reverse=reversing?w.reverse+dt:0;
  if(YellowLeadCandidate(cursor,owner.position)!=1&&w.reverse<3&&w.stagnant<12){w.age=w.slow=0;return;}
  const float dx=owner.position[0]-w.anchor[0],dz=owner.position[2]-w.anchor[2];
  if(dx*dx+dz*dz>3600&&!reversing){w.age=w.slow=0;memcpy(w.anchor,owner.position,12);}
  w.age+=dt;w.slow=fabs(speed)<2?w.slow+dt:0;
  if(!YellowRecoveryDue(w.age,w.slow,w.reverse,w.stagnant)||cursor.leg<0||unsigned(cursor.leg)>=yellowNavLegs.size())return;
  // First retry an already passed vertex. A repeated failure at this same
  // guide may use the target guide, but never skip the pending physical CP.
  const YellowNavPoint* point=nullptr;
  if(cursor.point)point=&yellowNavLegs[cursor.leg][cursor.point-1];
  else if(cursor.leg)point=&yellowNavLegs[cursor.leg-1].back();
  if(!point){w.age=w.slow=0;return;}
  bool repeated=cursor.recoveryPoint==cursor.point&&cursor.recoveryAttempts>0;
  bool gateApproach=false;
  if(repeated){point=&yellowNavLegs[cursor.leg][cursor.point];gateApproach=cursor.point+1==yellowNavLegs[cursor.leg].size();}
  const float rx=point->p[0]-owner.position[0],rz=point->p[2]-owner.position[2];
  if(rx*rx+rz*rz>4000000){w.age=w.slow=0;return;}
  // IVehicleAI interface and native ResetVehicleToRoadPos verified against
  // the executable and live racer vtable; native code places and resets AI.
  auto iface=ai+0x4C;auto table=*reinterpret_cast<unsigned**>(iface);
  const BYTE guard[]={0x53,0x8B,0x5C,0x24,0x08,0x56,0x57};
  if(table!=reinterpret_cast<unsigned*>(0x892640)||table[23]!=0x422730||memcmp(reinterpret_cast<void*>(0x422730),guard,sizeof(guard))){w.age=w.slow=0;return;}
  float p[3],d[3];memcpy(p,point->p,12);memcpy(d,point->d,12);
  float placedStation=-1;bool forward=SelectYellowRecoveryForward(cursor,owner,p,d,&placedStation);
  if(!forward&&gateApproach){p[0]-=25*d[0];p[2]-=25*d[2];}
  bool placed=reinterpret_cast<bool(__thiscall*)(void*,float*,float*)>(0x422730)(iface,p,d);
  if(!placed){w.cooldown=now;w.age=w.slow=0;Log("YELLOW_AI_RECOVERY_REFUSED racer=%u native_placement_failed=1",owner.slot);return;}
  if(cursor.recoveryPoint!=cursor.point){cursor.recoveryPoint=cursor.point;cursor.recoveryAttempts=0;}++cursor.recoveryAttempts;
  unsigned oldGuide=cursor.point;
  bool actualVerified=false;
  if(forward&&placedStation>=0){cursor.recoveryStation=placedStation;YellowDrivingOwner placedOwner{};
   if(YellowDrivingOwnerOf(cursor.nav,placedOwner)){float x=placedOwner.position[0]-p[0],z=placedOwner.position[2]-p[2];
    actualVerified=x*x+z*z<900&&fabs(placedOwner.position[1]-p[1])<5;
    if(actualVerified)SyncYellowInternalGuides(cursor,placedStation);
   }
  }
  bool wrongWay=w.reverse>=3;
  cursor.failedAt=cursor.plannedAt=0;w.cooldown=now;w.age=w.slow=w.reverse=w.stagnant=0;w.furthest=w.progress=-1;memcpy(w.anchor,p,12);
  Log("YELLOW_RECOVERY_GUIDE_SYNC racer=%u CP=%d before=%u after=%u station=%.2f actual_verified=%u physical_CP_unchanged=1",owner.slot,owner.leg,oldGuide,cursor.point,placedStation,actualVerified);
  Log("YELLOW_AI_RECOVERY racer=%u CP=%d guide=%u forward_100m=%u repeated=%u gate_approach=%u wrong_way_progress=%u skip_real_CP=0 native_ResetVehicleToRoadPos=1 p=%.2f,%.2f,%.2f",owner.slot,owner.leg,cursor.point,forward,repeated,gateApproach,wrongWay,p[0],p[1],p[2]);
 }__except(EXCEPTION_EXECUTE_HANDLER){Log("YELLOW_AI_RECOVERY_REFUSED fault=%08X",GetExceptionCode());}
}
