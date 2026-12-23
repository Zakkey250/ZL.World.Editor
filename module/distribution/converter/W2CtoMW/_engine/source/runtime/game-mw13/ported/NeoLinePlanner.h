#pragma once
#include "YellowRacingLine.h"
#include "../NeoAI/Types.h"
#include "NeoCorridorPolicy.h"
#include "NeoRoadSupport.h"
#include "NeoCorridorRelax.h"
// Speed preview extends the current lane beyond the rolling planner horizon.
// Switching abruptly to the authored centreline creates a fictitious corner
// every time a new plan is built. This is preview geometry, never an unchecked
// steering target: execution still requires its own collision/traffic sweep.
static bool NeoPreviewPoint(const YellowRacingLine& line,const std::vector<YellowRecoveryPoint>& road,float station,Vec3& point){
 if(YellowLineSample(line.points,station,point))return true;
 if(line.points.size()<2||station<=line.points.back().station)return false;
 const auto& last=line.points.back();Vec3 center{},before{},after{},next{},nextBefore{},nextAfter{};
 if(!YellowLineSample(road,last.station,center)||!YellowLineSample(road,std::max(road.front().station,last.station-2),before)||
    !YellowLineSample(road,std::min(road.back().station,last.station+2),after)||!YellowLineSample(road,station,next)||
    !YellowLineSample(road,std::max(road.front().station,station-2),nextBefore)||!YellowLineSample(road,std::min(road.back().station,station+2),nextAfter))return false;
 auto tangent=mwneo::UnitXZ({after.x-before.x,0,after.z-before.z}),future=mwneo::UnitXZ({nextAfter.x-nextBefore.x,0,nextAfter.z-nextBefore.z});
 if(mwneo::LengthXZ(tangent)<.9f||mwneo::LengthXZ(future)<.9f)return false;
 float lateral=mwneo::CrossXZ(tangent,{last.p[0]-center.x,0,last.p[2]-center.z});
 float longitudinal=mwneo::DotXZ(tangent,{last.p[0]-center.x,0,last.p[2]-center.z});
 point={next.x-future.z*lateral+future.x*longitudinal,next.y+last.p[1]-center.y,next.z+future.x*lateral+future.z*longitudinal};return true;
}
// The speed envelope must describe the selected driving line. An authored
// route embedded in a wall can bend sharply while the usable lane is straight.
static float NeoDrivingCurvature(const YellowRacingLine& line,const std::vector<YellowRecoveryPoint>& road,float station){
 if(line.points.size()<2||road.size()<2)return -1;
 auto shape=[&](float s,Vec3& result){Vec3 before{},center{},after{};
  if(!NeoPreviewPoint(line,road,std::max(line.points.front().station,s-6),before)||
     !NeoPreviewPoint(line,road,s,center)||!NeoPreviewPoint(line,road,std::min(road.back().station,s+6),after))return false;
  result={center.x*.5f+(before.x+after.x)*.25f,center.y,center.z*.5f+(before.z+after.z)*.25f};return true;
 };
 Vec3 a{},b{},c{};
 // Tiny lane-grid corrections must not masquerade as a tight road bend.
 // Apply the same symmetric shape filter before fitting the 36 m curvature
 // window; steering/body sweeps still use the actual selected geometry.
 if(!shape(std::max(line.points.front().station,station-18),a)||
    !shape(station,b)||!shape(std::min(road.back().station,station+18),c))return -1;
 return mwneo::Curve({a.x,a.y,a.z},{b.x,b.y,b.z},{c.x,c.y,c.z});
}
// Fit one shared tangent at each knot, then validate the densely sampled
// curve. Filtering only speed curvature leaves the actual steering polyline
// kinked. Reject the entire fit if it cuts a wall, loses support, or increases
// predicted traffic contact; the checked polyline remains the fallback.
static bool NeoCurveLine(const CollisionWorld& collision,YellowRacingLine& line,float halfWidth,const YellowTrafficPoint* traffic,unsigned count,bool softTraffic,float speed,const float* initialHeading,float initialCurveLimit){
 if(line.points.size()<3)return false;
 const auto& points=line.points;std::vector<mwneo::Point> tangents(points.size());
 for(unsigned i=0;i<points.size();++i){
  unsigned before=i?i-1:0,after=std::min(unsigned(points.size()-1),i+1);
  float span=points[after].station-points[before].station;if(span<=.01f)return false;
  auto delta=mwneo::Point{points[after].p[0]-points[before].p[0],0,points[after].p[2]-points[before].p[2]};
  float scale=std::min(1.f/span,1.5f/std::max(.001f,mwneo::LengthXZ(delta)));
  tangents[i]={delta.x*scale,0,delta.z*scale};
 }
 if(initialHeading){auto h=mwneo::UnitXZ({initialHeading[0],0,initialHeading[2]});if(mwneo::LengthXZ(h)<.9f)return false;
  float magnitude=mwneo::LengthXZ(tangents.front());tangents.front()={h.x*magnitude,0,h.z*magnitude};}
 const float width=std::clamp(halfWidth,.8f,3.5f)+.35f,start=points.front().station;
 YellowRacingLine fitted;fitted.edgeChecks=line.edgeChecks;fitted.truncated=line.truncated;fitted.points.reserve(points.size()*5);fitted.points.push_back(points.front());
 for(unsigned i=1;i<points.size();++i){const auto& a=points[i-1];const auto& b=points[i];float span=b.station-a.station;if(span<=.01f)return false;
  unsigned steps=std::max(2u,unsigned(std::ceil(mwel_math::Hypot(b.p[0]-a.p[0],b.p[2]-a.p[2])/2.f)));
  for(unsigned j=1;j<=steps;++j){float t=float(j)/steps,t2=t*t,t3=t2*t;
   float aa=2*t3-3*t2+1,ab=-2*t3+3*t2,ta=t3-2*t2+t,tb=t3-t2;
   Vec3 candidate{aa*a.p[0]+ab*b.p[0]+span*(ta*tangents[i-1].x+tb*tangents[i].x),a.p[1]+t*(b.p[1]-a.p[1]),aa*a.p[2]+ab*b.p[2]+span*(ta*tangents[i-1].z+tb*tangents[i].z)},surface;
   if(!YellowAimGround(collision,candidate,candidate.y,.75f,surface))return false;
   float station=a.station+t*span;const auto& previous=fitted.points.back();Vec3 from{previous.p[0],previous.p[1],previous.p[2]};
   if(!YellowLineSupported(collision,from,surface,width,.75f,i==1&&j==1))return false;
   if(i==1&&initialHeading&&initialCurveLimit>0){
    auto delta=mwneo::Point{surface.x-points.front().p[0],0,surface.z-points.front().p[2]};float square=mwneo::DotXZ(delta,delta);
    auto h=mwneo::UnitXZ({initialHeading[0],0,initialHeading[2]});
    if(square>.01f&&2*fabs(mwneo::CrossXZ(h,delta))/square>initialCurveLimit+.0001f)return false;
   }
   float originalFrom[]={a.p[0]+(t-1.f/steps)*(b.p[0]-a.p[0]),a.p[1]+(t-1.f/steps)*(b.p[1]-a.p[1]),a.p[2]+(t-1.f/steps)*(b.p[2]-a.p[2])};
   float originalTo[]={a.p[0]+t*(b.p[0]-a.p[0]),a.p[1]+t*(b.p[1]-a.p[1]),a.p[2]+t*(b.p[2]-a.p[2])};
   Vec3 oldFrom{originalFrom[0],originalFrom[1],originalFrom[2]},oldTo{originalTo[0],originalTo[1],originalTo[2]};
   float begin=YellowTrafficArrival(previous.station-start,speed),end=YellowTrafficArrival(station-start,speed);
   for(unsigned k=0;k<count;++k){bool oldClear=YellowPredictedTrafficClear(oldFrom,oldTo,traffic[k],width+.25f,begin,end);
    bool newClear=YellowPredictedTrafficClear(from,surface,traffic[k],width+.25f,begin,end);
    if(!newClear&&(traffic[k].indestructible||!softTraffic||oldClear))return false;}
   fitted.points.push_back({{surface.x,surface.y,surface.z},station});
  }
 }
 line=std::move(fitted);return true;
}
static void NeoSmoothLine(const CollisionWorld& collision,YellowRacingLine& line,float halfWidth,const YellowTrafficPoint* traffic,unsigned count,bool softTraffic=false,float speed=0,const float* initialHeading=nullptr,float initialCurveLimit=0,float wallReserve=0,bool relaxCorridor=false){
 const float width=std::clamp(halfWidth,.8f,3.5f)+.35f;
 if(relaxCorridor)NeoRelaxCorridor(line.points,[&](unsigned i,float* p){
  const auto& a=line.points[i-1];const auto& b=line.points[i];const auto& c=line.points[i+1];Vec3 surface;
  if(!YellowAimGround(collision,{p[0],p[1],p[2]},p[1],.75f,surface))return false;
  if(i==1&&initialHeading&&initialCurveLimit>0){
   float dx=surface.x-a.p[0],dz=surface.z-a.p[2],square=dx*dx+dz*dz,hn=mwel_math::Hypot(initialHeading[0],initialHeading[2]);
   if(square<.01f||hn<.9f||2*fabs(initialHeading[0]*dz-initialHeading[2]*dx)/(hn*square)>initialCurveLimit+.0001f)return false;
  }
  Vec3 from{a.p[0],a.p[1],a.p[2]},to{c.p[0],c.p[1],c.p[2]},old{b.p[0],b.p[1],b.p[2]};
  if(wallReserve>0){float dx=to.x-from.x,dz=to.z-from.z,n=mwel_math::Hypot(dx,dz);
   if(n>.1f&&YellowLaneReserve(collision,old,dx/n,dz/n,width,wallReserve)&&!YellowLaneReserve(collision,surface,dx/n,dz/n,width,wallReserve))return false;
  }
  if(!YellowGateEdgeClear(line.passage,from,surface,line.points[i].station,line.points[i-1].station)||!YellowGateEdgeClear(line.passage,surface,to,line.points[i+1].station,line.points[i].station)||
     !YellowLineSupported(collision,from,surface,width,.75f)||!YellowLineSupported(collision,surface,to,width,.75f))return false;
  float start=line.points.front().station,ta=YellowTrafficArrival(a.station-start,speed),tb=YellowTrafficArrival(b.station-start,speed),tc=YellowTrafficArrival(c.station-start,speed);
  for(unsigned k=0;k<count;++k){
   unsigned oldRisk=!YellowPredictedTrafficClear(from,old,traffic[k],width+.25f,ta,tb)+!YellowPredictedTrafficClear(old,to,traffic[k],width+.25f,tb,tc);
   unsigned newRisk=!YellowPredictedTrafficClear(from,surface,traffic[k],width+.25f,ta,tb)+!YellowPredictedTrafficClear(surface,to,traffic[k],width+.25f,tb,tc);
   if((!softTraffic&&newRisk)||newRisk>oldRisk||(traffic[k].indestructible&&newRisk))return false;
  }
  p[1]=surface.y;return true;
 });
 // Let a newly chosen lane settle instead of retaining residual zigzags
 // after a fixed four passes. Stop early once movement is sub-centimetre;
 // every accepted move still uses the same wall, support and traffic checks.
 for(unsigned pass=0;pass<8;++pass){float largestMove=0;
 for(unsigned i=1;i+1<line.points.size();++i){
  const auto& a=line.points[i-1];auto& b=line.points[i];const auto& c=line.points[i+1];float span=c.station-a.station;if(span<.01f)continue;
  float t=(b.station-a.station)/span;
  Vec3 candidate{b.p[0]*.5f+(a.p[0]+t*(c.p[0]-a.p[0]))*.5f,b.p[1],b.p[2]*.5f+(a.p[2]+t*(c.p[2]-a.p[2]))*.5f},surface;
  if(!YellowAimGround(collision,candidate,candidate.y,.75f,surface))continue;
  if(wallReserve>0){
   float dx=c.p[0]-a.p[0],dz=c.p[2]-a.p[2],span=mwel_math::Hypot(dx,dz);
   if(span>.1f&&YellowLaneReserve(collision,{b.p[0],b.p[1],b.p[2]},dx/span,dz/span,width,wallReserve)&&
      !YellowLaneReserve(collision,surface,dx/span,dz/span,width,wallReserve))continue;
  }
  if(i==1&&initialHeading&&initialCurveLimit>0){
   float dx=surface.x-a.p[0],dz=surface.z-a.p[2],square=dx*dx+dz*dz,hn=mwel_math::Hypot(initialHeading[0],initialHeading[2]);
   if(square<.01f||hn<.9f||2*fabs(initialHeading[0]*dz-initialHeading[2]*dx)/(hn*square)>initialCurveLimit+.0001f)continue;
  }
  Vec3 from{a.p[0],a.p[1],a.p[2]},to{c.p[0],c.p[1],c.p[2]};float p[]={surface.x,surface.y,surface.z};
  if(relaxCorridor&&(!YellowGateEdgeClear(line.passage,from,surface,line.points[i].station,line.points[i-1].station)||!YellowGateEdgeClear(line.passage,surface,to,line.points[i+1].station,line.points[i].station)))continue;
  if(!YellowLineSupported(collision,from,surface,width,.75f)||!YellowLineSupported(collision,surface,to,width,.75f))continue;
  if(softTraffic){
   bool increasesRisk=false;float start=line.points.front().station;
   float ta=YellowTrafficArrival(a.station-start,speed),tb=YellowTrafficArrival(b.station-start,speed),tc=YellowTrafficArrival(c.station-start,speed);
   Vec3 old{b.p[0],b.p[1],b.p[2]};
   for(unsigned k=0;k<count;++k){
    unsigned oldRisk=!YellowPredictedTrafficClear(from,old,traffic[k],width+.25f,ta,tb)+!YellowPredictedTrafficClear(old,to,traffic[k],width+.25f,tb,tc);
    unsigned newRisk=!YellowPredictedTrafficClear(from,surface,traffic[k],width+.25f,ta,tb)+!YellowPredictedTrafficClear(surface,to,traffic[k],width+.25f,tb,tc);
    if(newRisk>oldRisk||(traffic[k].indestructible&&newRisk)){increasesRisk=true;break;}
   }
   if(increasesRisk)continue;
  }else if(!YellowTrafficCorridor(a.p,p,traffic,count,width)||!YellowTrafficCorridor(p,c.p,traffic,count,width))continue;
  largestMove=std::max(largestMove,mwel_math::Hypot(b.p[0]-p[0],b.p[2]-p[2]));memcpy(b.p,p,12);
 }
 if(largestMove<.01f)break;
 }
}
