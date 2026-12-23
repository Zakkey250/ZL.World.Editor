#pragma once
#include "NeoRespawnGeometry.h"
static unsigned NeoRespawn(const mwneo::Vehicle& v,void* ai){
 if(!neoSettings.enabled||neoSettings.controller!=2||editorStock||!W2MW_IsWorldActiveV1())return 0;
 auto vt=*reinterpret_cast<unsigned**>(ai);
 const BYTE guard[]={0x53,0x8B,0x5C,0x24,0x08,0x56,0x57};
 auto events=GetModuleHandleW(L"MWEventLoader.asi");auto local=events?reinterpret_cast<unsigned(__cdecl*)()>(GetProcAddress(events,"MWEL_LocalRaceTestV1")):nullptr;
 bool localPlayer=(neoSettings.testMode&&neoSettings.autoStart)||(local&&local());
 if((vt!=reinterpret_cast<unsigned*>(0x892640)&&!(vt==reinterpret_cast<unsigned*>(0x8929F0)&&localPlayer))||
    vt[23]!=0x422730||memcmp(reinterpret_cast<void*>(0x422730),guard,sizeof(guard)))return 0;
 auto primary=static_cast<BYTE*>(ai)-0x4C;auto sim=*reinterpret_cast<BYTE**>(primary+0x34);
 if(!sim||*reinterpret_cast<unsigned*>(sim+8)!=v.handle)return 0;
 auto race=*reinterpret_cast<BYTE**>(0x91E000);if(!race||*reinterpret_cast<unsigned*>(race+0x1960)!=1||!race[0x198A]||!race[0x1978])return 0;
 unsigned count=*reinterpret_cast<unsigned*>(race+0x1958);if(count>16)return 0;
 for(unsigned i=0;i<count;++i){
  auto info=race+0x18+i*0x194;auto& state=neoProviders[i];
  if(*reinterpret_cast<unsigned*>(info)!=v.handle||state.key!=v.handle||state.race!=race||state.hash!=EditorRouteCourseHash()||info[0x21]||*reinterpret_cast<unsigned*>(info+0x1C))continue;
  int leg=*reinterpret_cast<int*>(info+0x2C);unsigned lap=*reinterpret_cast<unsigned*>(info+0x28);
  if(leg!=state.leg||lap!=state.lap)return 0;
  auto found=state.roads.find(leg);if(found==state.roads.end()||found->second.points.size()<2)return 0;
  const auto& authored=found->second.points;float reference=state.recoveryAnchor.Reference(state.station),cursor=reference,p[]={v.position.x,v.position.y,v.position.z};
  if(!NeoProjectRoad(authored,{p[0],p[1],p[2]},reference,cursor,100,8,90)){
   auto measured=NeoGroundTrajectory(collision,authored,reference,p,0);
   // A wedged car may be outside the projection corridor entirely.  Recovery
   // must still search backward from its last committed same-leg station; all
   // destination poses are independently grounded, swept and continuation
   // checked below, and can never advance CP/lap progress.
   if(!NeoProjectSupportedRoad(collision,measured,{p[0],p[1],p[2]},reference,cursor,90,&authored)){
    cursor=std::min(reference,state.station);
    Log("MW_NEOAI_RESPAWN_OFF_ROUTE key=%u CP=%d station=%.3f search_from_committed=1",v.handle,leg,cursor);
   }
  }
  // Never place ahead of this car's current geometric position, its already
  // committed progress, or its pending CP. Retain the chosen branch and lap.
  cursor=std::min(cursor,state.station);auto road=NeoGroundTrajectory(collision,authored,cursor,p,0,220.f);
  unsigned candidates=0,groundRejected=0,heightRejected=0,distanceRejected=0,poseRejected=0,historyRejected=0,occupiedRejected=0,continuationRejected=0;
  BeginYellowBarrierQuery({p[0],p[1],p[2]});
  // A multi-car pile can occupy every nearby recovery slot. Search farther
  // back on the same committed CP leg so each racer gets an independent,
  // verified pose instead of refusing recovery behind the first car.
  // Do not put the car back on the exact pose where the jam was detected.
  // Several authored lines pass through a fixed support or wall; a zero-metre
  // placement was valid as a static pose but immediately repeated the same
  // collision.  One car-length of run-up gives the freshly rebuilt guidance a
  // clear approach while remaining strictly behind committed race progress.
  for(float back:{6.f,12.f,20.f,32.f,48.f,64.f,96.f,128.f,160.f,192.f}){
   float station=std::max(road.front().station,cursor-back);Vec3 center{},a{},b{};
   if(!YellowLineSample(road,station,center)||!YellowLineSample(road,std::max(road.front().station,station-2),a)||!YellowLineSample(road,std::min(road.back().station,station+2),b))continue;
   auto direction=mwneo::UnitXZ({b.x-a.x,b.y-a.y,b.z-a.z});if(mwneo::LengthXZ(direction)<.9f)continue;
   float current=mwneo::CrossXZ(direction,{p[0]-center.x,0,p[2]-center.z});
   for(float offset:{0.f,current,current-3,current+3,current-6,current+6,-6.f,6.f,-12.f,12.f,-24.f,24.f,-36.f,36.f}){
    if(fabs(offset)>NeoLaneExtent)continue;
    Vec3 candidate{center.x-direction.z*offset,center.y,center.z+direction.x*offset},surface;
    // A stranded car can rest on a prop, embankment or wrong deck several
    // metres above the authored line.  The destination is independently
    // ground/pose/continuation checked, so comparing it to the bad current
    // height must not prevent a same-leg recovery.
    ++candidates;
    if(!YellowAimGround(collision,candidate,center.y,.75f,surface)){++groundRejected;continue;}
    if(fabs(surface.y-p[1])>30){++heightRejected;continue;}
    if(!NeoRespawnDistanceAllowed(v.position,surface)){++distanceRejected;continue;}
    if(!NeoRespawnPoseClear(collision,v,surface,direction)){++poseRejected;continue;}
    if(!state.respawnHistory.Allows({surface.x,surface.y,surface.z},state.station)){++historyRejected;continue;}
    auto list=*reinterpret_cast<BYTE***>(0x92CD1C);unsigned vehicles=*reinterpret_cast<unsigned*>(0x92CD24);bool occupied=false;
    if(!list||vehicles>128)return 0;
    for(unsigned j=0;j<vehicles;++j){auto other=list[j];NeoBodyMotion body;if(!other||*reinterpret_cast<unsigned*>(other)!=0x8AA828||*reinterpret_cast<unsigned*>(other-0x78)==v.handle||!NeoReadBody(other,body))continue;
     if(fabs(body.position[1]-surface.y)>3)continue;
     float ownCore=std::max(0.f,v.halfLength-v.halfWidth),otherCore=std::max(0.f,body.halfLength-body.halfWidth);
     if(YellowSegmentDistance(surface.x-direction.x*ownCore,surface.z-direction.z*ownCore,surface.x+direction.x*ownCore,surface.z+direction.z*ownCore,
        body.position[0]-body.heading[0]*otherCore,body.position[2]-body.heading[2]*otherCore,body.position[0]+body.heading[0]*otherCore,body.position[2]+body.heading[2]*otherCore)<v.halfWidth+body.halfWidth+.7f){occupied=true;break;}
    }if(occupied){++occupiedRejected;continue;}
    if(!NeoRespawnContinuation(collision,v,surface,direction,road,station,offset)){++continuationRejected;continue;}
    // A native rejection or a failed post-placement continuation must not
    // select this same requested pose indefinitely on the next recovery.
    state.respawnHistory.Record({surface.x,surface.y,surface.z},state.station);
    float position[]={surface.x,surface.y,surface.z},heading[]={direction.x,direction.y,direction.z};
    bool placed=reinterpret_cast<bool(__thiscall*)(void*,float*,float*)>(0x422730)(ai,position,heading);
    auto vehicle=*reinterpret_cast<BYTE**>(primary+0x48);NeoBodyMotion actual{};bool read=NeoReadBody(vehicle,actual);
    bool verified=placed&&read&&mwneo::Distance({actual.position[0],actual.position[1],actual.position[2]},{surface.x,surface.y,surface.z})<3&&
       mwneo::DotXZ(direction,{actual.heading[0],actual.heading[1],actual.heading[2]})>.7f;
    if(verified){
     Vec3 actualPose{actual.position[0],actual.position[1],actual.position[2]};mwneo::Point actualHeading{actual.heading[0],actual.heading[1],actual.heading[2]};
     float actualOffset=mwneo::CrossXZ(direction,{actualPose.x-center.x,0,actualPose.z-center.z});
     verified=NeoRespawnPoseClear(collision,v,actualPose,actualHeading)&&NeoRespawnContinuation(collision,v,actualPose,actualHeading,road,station,actualOffset);
    }
    bool progressUnchanged=*reinterpret_cast<int*>(info+0x2C)==leg&&*reinterpret_cast<unsigned*>(info+0x28)==lap;
    if(verified&&progressUnchanged){
     state.recoveryAnchor.Arm(station);
    }
    Log("MW_NEOAI_RESPAWN key=%u CP=%d station_before=%.3f placement_station=%.3f behind_m=%.3f native_return=%u actual_verified=%u physical_CP_unchanged=%u chosen_branch_retained=1 continuation_checked=1 position_before=%.3f,%.3f,%.3f position_after=%.3f,%.3f,%.3f",
       v.handle,leg,state.station,station,cursor-station,unsigned(placed),unsigned(verified),unsigned(progressUnchanged),p[0],p[1],p[2],actual.position[0],actual.position[1],actual.position[2]);
    state.line={};state.grounded.clear();state.through.clear();state.planned=0;state.escape={};state.reverseCache={};state.forwardCache={};
    // Keep state.station monotonic; ordinary guidance can reacquire this same
    // road through its recovery projection. No timers/ranks/CP writes here.
    return verified&&progressUnchanged?1u:2u;
   }
  }
  Log("MW_NEOAI_RESPAWN_NO_POSE key=%u CP=%d committed=%.3f cursor=%.3f candidates=%u ground=%u height=%u distance=%u pose=%u history=%u occupied=%u continuation=%u grounded_back_m=220",v.handle,leg,state.station,cursor,candidates,groundRejected,heightRejected,distanceRejected,poseRejected,historyRejected,occupiedRejected,continuationRejected);
 }return 0;
}
#pragma comment(linker,"/EXPORT:W2MW_NeoRecoverV1=_W2MW_NeoRecoverV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_NeoRecoverV1(const mwneo::Vehicle* v,void* ai){
 if(!v||!ai||v->size!=sizeof(*v)||v->version!=mwneo::AbiVersion||!mwneo::Finite(v->position)||!mwneo::Finite(v->heading))return 0;
 __try{return NeoRespawn(*v,ai);}__except(EXCEPTION_EXECUTE_HANDLER){Log("MW_NEOAI_RESPAWN_REFUSED fault=%08X",GetExceptionCode());return 0;}
}
