#pragma once
#include "../../../NFSMWNativeFreeRoamRacers/include/EncounterDirectionalTrail.h"
static bool YellowCustomThroughCP(const std::vector<YellowRecoveryPoint>& current,const std::vector<YellowRecoveryPoint>& next,float station,std::vector<YellowRecoveryPoint>& combined){
 if(current.size()<2||next.size()<2||!std::isfinite(station)||station<0||station>current.back().station||current.back().station-station>300)return false;
 // Only extend an already contiguous authored edge chain. Never fill a gap.
 float gap=0;for(unsigned k=0;k<3;++k){float d=current.back().p[k]-next.front().p[k];gap+=d*d;}if(gap>0.000001f)return false;
 combined=current;const float offset=current.back().station;
 for(unsigned i=1;i<next.size();++i){auto point=next[i];point.station+=offset;combined.push_back(point);}return true;
}
static bool YellowOriginalCustomAim(const std::vector<YellowRecoveryPoint>& route,float station,const float* p,const float* heading,float speed,float* target){
 if(route.size()<2||station<0||station>route.back().station)return false;
 native_freeroam::encounter_custom::DirectionalTrail trail;
 native_freeroam::battle::Point routeForward{};bool haveDirection=false;
 const float lower=station,upper=std::min(route.back().station,station+160);
 for(unsigned i=1;i<route.size();++i){const auto& a=route[i-1];const auto& b=route[i];float span=b.station-a.station;
  if(span<.001f||b.station<lower||a.station>upper)continue;
  float start=std::max(lower,a.station),finish=std::min(upper,b.station);
  const auto direction=native_freeroam::battle::Sub({b.p[0],b.p[1],b.p[2]},{a.p[0],a.p[1],a.p[2]});
  if(!haveDirection&&b.station>station+.01f){routeForward=native_freeroam::battle::UnitXZ(direction);haveDirection=native_freeroam::battle::Length(routeForward)>.9f;}
  for(float s=start;;s=std::min(finish,s+10)){
   float t=(s-a.station)/span;trail.Record({a.p[0]+t*direction.x,a.p[1]+t*direction.y,a.p[2]+t*direction.z},direction);
   if(s>=finish)break;
  }
 }
 if(!haveDirection)return false;
 // The original trail preserves vehicle-forward travel on a heading mismatch.
 // For an authored race, the ordered branch toward the next CP owns direction,
 // including a start grid whose vehicle heading points away from that branch.
 auto forward=native_freeroam::battle::UnitXZ({heading[0],heading[1],heading[2]});
 if(station<10&&fabs(speed)<2)forward=routeForward;
 if(native_freeroam::battle::Length(forward)<.9f)forward=routeForward;
 auto hint=trail.Select({p[0],p[1],p[2]},speed,forward);if(!hint.valid)return false;
 // Keep CustomAI's look-ahead distance, but bind its synthetic flat aim to
 // this branch's 3D node polyline. A chord at car height can lie below a rising
 // road or outside a bend, repeatedly triggering native reverse/avoidance.
 const float horizon=std::clamp(fabs(speed)*1.2f+20.f,40.f,140.f);
 // Long chords may aim across the main road instead of entering a curved
 // sub route. Bound the chord to the selected polyline's corridor, while
 // retaining full lookahead and lane freedom on straight road sections.
 float aimStation=std::min(route.back().station,station+horizon);
 for(unsigned attempt=0;attempt<8;++attempt){
  float goal[3]{};if(!YellowRoadAim(route,station,aimStation-station,goal))return false;
  float origin[3]{};if(!YellowRoadAim(route,station,0,origin))return false;
  float dx=goal[0]-origin[0],dz=goal[2]-origin[2],square=dx*dx+dz*dz;bool follows=true;
  for(const auto& node:route){if(node.station<=station||node.station>=aimStation)continue;
   float t=square>.001f?std::clamp(((node.p[0]-origin[0])*dx+(node.p[2]-origin[2])*dz)/square,0.f,1.f):0;
   if(std::hypot(node.p[0]-origin[0]-dx*t,node.p[2]-origin[2]-dz*t)>3.f){follows=false;break;}}
  if(follows||aimStation-station<=12.f)break;aimStation=station+(aimStation-station)*.65f;
 }
 for(unsigned i=1;i<route.size();++i){const auto& a=route[i-1];const auto& b=route[i];
  if(b.station<aimStation)continue;float span=b.station-a.station;if(span<.001f)continue;
  float t=std::clamp((aimStation-a.station)/span,0.f,1.f);
   // This is a reference candidate. The corridor selector below retains
   // the car's lane or chooses a supported passing lane before issuing it.
   for(unsigned k=0;k<3;++k)target[k]=a.p[k]+t*(b.p[k]-a.p[k]);return true;
 }return false;
}
