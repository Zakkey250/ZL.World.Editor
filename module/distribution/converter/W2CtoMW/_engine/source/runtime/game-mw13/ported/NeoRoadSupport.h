#pragma once
static bool NeoProjectRoad(const std::vector<YellowRecoveryPoint>& road,Vec3 position,float reference,float& cursor,float back=40,float height=4,float ahead=16,float maximumAhead=90){
 ahead=std::clamp(ahead,16.f,std::clamp(maximumAhead,90.f,220.f));
 float best=1e30f;bool found=false;
 for(unsigned i=1;i<road.size();++i){auto a=road[i-1],b=road[i];if(b.station<reference-back||a.station>reference+ahead)continue;
  float dx=b.p[0]-a.p[0],dz=b.p[2]-a.p[2],square=dx*dx+dz*dz;if(square<.001f)continue;
  float rawT=((position.x-a.p[0])*dx+(position.z-a.p[2])*dz)/square;
  float rawStation=a.station+rawT*(b.station-a.station);
  // A wider lateral corridor must not turn a distant segment endpoint into
  // a valid longitudinal projection (e.g. a 70 m setback on a straight road).
  if(rawStation<reference-back||rawStation>reference+ahead)continue;
  float t=std::clamp(rawT,0.f,1.f),station=a.station+t*(b.station-a.station);
  if(fabs(position.y-a.p[1]-t*(b.p[1]-a.p[1]))>height||station<reference-back||station>reference+ahead)continue;
  float distance=std::hypot(position.x-a.p[0]-t*dx,position.z-a.p[2]-t*dz),score=distance+fabs(station-reference)*.02f;
  if(distance<NeoRouteTolerance&&score<best){best=score;cursor=station;found=true;}
 }return found;
}
static bool NeoProjectLine(const YellowRacingLine& line,Vec3 position,float reference,float& cursor){return NeoProjectRoad(line.points,position,reference,cursor);}
#include "NeoGroundTrajectory.h"
// Height-authored curves can interpolate several metres below a hill. Only
// accept their measured-ground projection when both the car and projected
// path have actual support on the same local deck. Search bounds/topology and
// the normal height tolerance remain unchanged; no arbitrary taller search.
static bool NeoProjectSupportedRoad(const CollisionWorld& world,const std::vector<YellowRecoveryPoint>& grounded,Vec3 position,float reference,float& cursor,float ahead,const std::vector<YellowRecoveryPoint>* authored=nullptr,float maximumAhead=90){
 RayHit bodyFloor,pathFloor;Vec3 onPath{};float candidate=reference;
 if(!world.Ray({position.x,position.y+1,position.z},{position.x,position.y-3,position.z},bodyFloor,true)||
    !NeoProjectRoad(grounded,position,reference,candidate,40,4,ahead,maximumAhead)||!YellowLineSample(grounded,candidate,onPath)||
    !world.Ray({onPath.x,onPath.y+1,onPath.z},{onPath.x,onPath.y-3,onPath.z},pathFloor,true))return false;
 float deckTolerance=std::min(4.f,1.f+.35f*std::hypot(position.x-onPath.x,position.z-onPath.z));
 if(fabs(bodyFloor.point.y-pathFloor.point.y)>deckTolerance)return false;
 // If the authored height already identifies a supported different deck,
 // correcting it onto our floor would silently switch roads. Only heights
 // without such contrary support can use measured-ground interpolation.
 if(authored){Vec3 original{};RayHit originalFloor;
  if(YellowLineSample(*authored,candidate,original)&&world.Ray({original.x,original.y+1,original.z},{original.x,original.y-3,original.z},originalFloor,true)&&fabs(originalFloor.point.y-bodyFloor.point.y)>deckTolerance)return false;
 }
 cursor=candidate;return true;
}
