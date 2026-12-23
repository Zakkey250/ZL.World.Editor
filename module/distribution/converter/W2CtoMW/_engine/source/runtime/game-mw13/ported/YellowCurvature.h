#pragma once
#include "YellowCurvaturePolicy.h"
static unsigned YellowRaceRouteCurvature(unsigned key,const float* p,float speed,float* curvature){
#ifdef W2MW_NATIVE_AI_COMPARISON
 return 0;
#endif
 if(!W2MW_IsWorldActiveV1()||!key||!p||!curvature||!std::isfinite(speed))return 0;
 for(auto& cursor:yellowDrivingCursors){if(cursor.key!=key||!cursor.nav||cursor.hash!=EditorRouteCourseHash())continue;
  YellowDrivingOwner owner{};if(!YellowDrivingOwnerOf(cursor.nav,owner)||owner.key!=key||owner.race!=cursor.race||owner.leg!=cursor.leg)return 0;
  float station=0;if(!YellowCustomStation(cursor,p,speed,station))return 0;
  const auto& current=YellowLegRoad(cursor,cursor.leg);std::vector<YellowRecoveryPoint> through;
  bool joined=unsigned(cursor.leg+1)<yellowRecoveryLegs.size()&&YellowCustomThroughCP(current,YellowLegRoad(cursor,cursor.leg+1),station,through);
  return YellowRouteCurvature(joined?through:current,station,speed,*curvature)?1:0;
 }return 0;
}
#pragma comment(linker,"/EXPORT:W2MW_RaceRouteCurvatureV1=_W2MW_RaceRouteCurvatureV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_RaceRouteCurvatureV1(unsigned key,const float* p,float speed,float* curvature){
 __try{return YellowRaceRouteCurvature(key,p,speed,curvature);}__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
