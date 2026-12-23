#pragma once

#include "StockTeleport.h"
#include <NFSPluginSDK/Game.MW05/Types/ISuspension.h>

static void SampleReplacementWheels(){
 __try{
  using namespace NFSPluginSDK::MW05;
  auto body=StockWarpBody();
  if(!body||!body->_mCOMObject)return;
  auto owner=body->GetOwner();
  auto suspension=owner&&owner->_mCOMObject?owner->_mCOMObject->_mInterfaces.Find<ISuspension>():nullptr;
  if(!suspension||suspension->GetNumWheels()!=4)return;
  const auto p=body->GetPosition();
  for(unsigned i=0;i<4;i++){
   const auto wheel=suspension->GetWheelCenterPos(i);
   const bool zUp=std::abs(wheel.x-p.x)<10&&std::abs(wheel.y-p.y)<10;
   const Vec3 center=zUp?Vec3{wheel.y,wheel.z,wheel.x}:Vec3{wheel.x,wheel.y,wheel.z};
   const float radius=suspension->GetWheelRadius(i),road=suspension->GetWheelRoadHeight(i);
   RayHit floor;
   const bool found=collision.Ray({center.x,center.y+.25f,center.z},{center.x,center.y-5.f,center.z},floor,true);
   Log("ZL_WHEEL_CLEARANCE i=%u body=%.3f,%.3f,%.3f speed=%.3f wheel=%.4f,%.4f,%.4f radius=%.4f road=%.4f ground=%u bank=%u height=%.4f gap=%.4f",
       i,p.x,p.y,p.z,body->GetSpeed(),center.x,center.y,center.z,radius,road,
       unsigned(suspension->IsWheelOnGround(i)),unsigned(found),found?floor.point.y:0.f,found?center.y-radius-floor.point.y:0.f);
  }
 }__except(EXCEPTION_EXECUTE_HANDLER){
  Log("ZL_WHEEL_CLEARANCE_FAULT code=%08X",unsigned(GetExceptionCode()));
 }
}
static void SampleReplacementClearance(){
 if(!stockReplacement||!worldLogEnabled)return;
 static const bool enabled=GetPrivateProfileIntA("Replacement","ClearanceDiagnostics",0,
     Path("ZL.World.Loader/runtime.ini").c_str())!=0;
 if(!enabled)return;
 static DWORD last=0;
 const auto now=GetTickCount();
 if(now-last<150)return;
 last=now;
 SampleReplacementWheels();
}

// Reflections and the rear view share the driving camera's city. The source
// PVS also includes outlying scenery, so zone membership alone cannot choose
// which city's skyline belongs above the car.
static bool stockCameraInBayview=false;
// Diagnostic hook: ZL_STOCK_DAY forces a daytime sun so the added district can be
// inspected without its night lighting data. Default off.
static void StockDayHook(){
 static const bool enabled=GetEnvironmentVariableA("ZL_STOCK_DAY",nullptr,0)>0;
 if(!enabled)return;
 auto tod=*reinterpret_cast<BYTE**>(0x9B392C);
 if(tod)*reinterpret_cast<float*>(tod+8)=0.45f;
}
static void UpdateStockCityView(Vec3 eye){
 StockDayHook();
 StockWarp();
 SampleReplacementClearance();
 const Vec3 center{-eye.y,eye.z,eye.x};
 static bool initialized=false;
 static Vec3 previous{};
 if(initialized && Dot(Sub(previous,center),Sub(previous,center))<1.f)return;
 previous=center;
 bool local=false;
 for(const auto& zone:bayviewBackdropZones){
  if(!zone.contains(eye))continue;
  RayHit hit{};
  local=collision.Ray({center.x,center.y+25,center.z},{center.x,center.y-120,center.z},hit,true);
  break;
 }
 if(!initialized||local!=stockCameraInBayview)
  Log("ZL_STOCK_VIEW city=%s eye=%.1f,%.1f,%.1f",local?"Bayview":"Rockport",eye.x,eye.y,eye.z);
 initialized=true;
 stockCameraInBayview=local;
}
