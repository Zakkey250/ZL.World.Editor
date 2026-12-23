#pragma once
// Direction references retain a lane instead of pulling all cars to a rail.
static float YellowReferenceLane(unsigned slot,float lateral){
 if(!std::isfinite(lateral))return 0;
 if(fabs(lateral)>4)return std::clamp(lateral,-32.f,32.f);
 const float preference=float(int((slot+2)%3)-1)*3.f;
 return std::clamp(lateral*.95f+preference*.05f,-32.f,32.f);
}
struct YellowTrafficPoint {float p[3];float heading[3]{},velocity[3]{};float halfWidth=1.5f,halfLength=0;unsigned handle=0;bool raceOpponent=false,indestructible=false;float halfHeight=3;};
static bool YellowFixedObstacleNearby(const float* vehicle,const float* obstacle,float horizon){
 // Height at the car cannot classify a post farther down/up the same hill.
 // Elevation separation is tested against each future swept road segment.
 return mwel_math::Hypot(vehicle[0]-obstacle[0],vehicle[2]-obstacle[2])<=horizon;
}
// Fixed editor volumes are boxes, not rounded vehicle capsules. Sweep the
// vehicle centre through their expanded OBB; permit only an outward escape
// from pre-existing contact, never a route through the box.
static bool YellowFixedVolumeClear(Vec3 from,Vec3 to,const YellowTrafficPoint& box,float radius){
 float hn=mwel_math::Hypot(box.heading[0],box.heading[2]);if(hn<.01f)return false;
 float hx=box.heading[0]/hn,hz=box.heading[2]/hn;
 auto local=[&](Vec3 p){float x=p.x-box.p[0],z=p.z-box.p[2];return std::array<float,3>{-hz*x+hx*z,hx*x+hz*z,p.y-box.p[1]};};
 // Leave half a metre for the front/rear corner swing and pose latency.
 // A centreline clear by centimetres is insufficient for the rotating body.
 constexpr float bodyReserve=.5f;
 auto a=local(from),b=local(to);float bounds[]={box.halfWidth+radius+bodyReserve,box.halfLength+radius+bodyReserve,box.halfHeight+1.f};
 float enter=0,leave=1;bool inside=true;unsigned nearest=0;float penetration=-1e30f;
 for(unsigned i=0;i<3;++i){float gap=fabs(a[i])-bounds[i];inside&=gap<0;if(i<2&&gap>penetration){penetration=gap;nearest=i;}
  float d=b[i]-a[i];if(fabs(d)<.00001f){if(fabs(a[i])>=bounds[i])return true;continue;}
  float first=(-bounds[i]-a[i])/d,last=(bounds[i]-a[i])/d;if(first>last)std::swap(first,last);
  enter=std::max(enter,first);leave=std::min(leave,last);if(enter>=leave)return true;
 }
 if(inside&&a[nearest]*(b[nearest]-a[nearest])>=0&&fabs(b[nearest])-bounds[nearest]>penetration+.1f)return true;
 return false;
}
static float YellowTrafficPenalty(const YellowTrafficPoint& obstacle){return obstacle.indestructible?1e30f:(obstacle.raceOpponent?90.f:220.f);}
static float YellowSegmentDistance(float ax,float az,float bx,float bz,float cx,float cz,float dx,float dz){
 auto point=[](float x,float z,float a,float b,float c,float d){float ex=c-a,ez=d-b,n=ex*ex+ez*ez,t=n>.001f?std::clamp(((x-a)*ex+(z-b)*ez)/n,0.f,1.f):0;return mwel_math::Hypot(x-a-t*ex,z-b-t*ez);};
 float ex=bx-ax,ez=bz-az,fx=dx-cx,fz=dz-cz,det=ex*fz-ez*fx;
 if(fabs(det)>.00001f){float t=((cx-ax)*fz-(cz-az)*fx)/det,u=((cx-ax)*ez-(cz-az)*ex)/det;if(t>=0&&t<=1&&u>=0&&u<=1)return 0;}
 return std::min({point(ax,az,cx,cz,dx,dz),point(bx,bz,cx,cz,dx,dz),point(cx,cz,ax,az,bx,bz),point(dx,dz,ax,az,bx,bz)});
}
static bool YellowTrafficCorridor(const float* from,const float* to,const YellowTrafficPoint* cars,unsigned count,float halfWidth,float prediction=0){
 float dx=to[0]-from[0],dz=to[2]-from[2],square=dx*dx+dz*dz;
 if(square<.0001f)return false;
 for(unsigned i=0;i<count;++i){const auto& car=cars[i];
  if(car.indestructible){if(!YellowFixedVolumeClear({from[0],from[1],from[2]},{to[0],to[1],to[2]},car,halfWidth))return false;continue;}
  float p[]={car.p[0]+car.velocity[0]*prediction,car.p[1],car.p[2]+car.velocity[2]*prediction};
  const float t=((p[0]-from[0])*dx+(p[2]-from[2])*dz)/square;
  // Objects behind us and at another elevation cannot veto a passing lane.
  const float length=std::sqrt(square),extension=car.halfLength/length;
  if(t<=-extension||t>1+extension||fabs(p[1]-(from[1]+std::clamp(t,0.f,1.f)*(to[1]-from[1])))>3)continue;
  float h=mwel_math::Hypot(car.heading[0],car.heading[2]),core=std::max(0.f,car.halfLength-car.halfWidth);
  float hx=h>.5f?car.heading[0]/h:0,hz=h>.5f?car.heading[2]/h:0;
  float ax=p[0]-hx*core,az=p[2]-hz*core,bx=p[0]+hx*core,bz=p[2]+hz*core;
  float swept=YellowSegmentDistance(from[0],from[2],to[0],to[2],ax,az,bx,bz);
  if(swept<halfWidth+car.halfWidth){
   float initial=YellowSegmentDistance(from[0],from[2],from[0],from[2],ax,az,bx,bz);
   float final=YellowSegmentDistance(to[0],to[2],to[0],to[2],ax,az,bx,bz);
   // A car already in contact may back out or move away; it may not cut
   // through the other's body to reach an apparently clear endpoint.
   if(initial<halfWidth+car.halfWidth&&swept>=initial-.02f&&final>initial+.1f&&(from[0]-p[0])*dx+(from[2]-p[2])*dz>=0)continue;
   return false;
  }
 }return true;
}
// Continuous relative-motion sweep over this edge's arrival interval. A car
// crossing between two prediction samples must not disappear from the test.
static constexpr bool YellowFastTrafficBounds=true;
// Conservative separation only. Touching/overlapping or malformed bounds
// always continue through the original precise test, including escape rules.
static bool YellowTrafficBoundsSeparate(Vec3 a,Vec3 b,const YellowTrafficPoint& car,float radius){
 if(!std::isfinite(radius)||radius<0||!std::isfinite(car.p[0])||!std::isfinite(car.p[2])||
    !std::isfinite(a.x)||!std::isfinite(a.z)||!std::isfinite(b.x)||!std::isfinite(b.z))return false;
 // Leave a small extra margin; reject only strict, unambiguous separation.
 radius+=.01f;
 return (a.x<car.p[0]-radius&&b.x<car.p[0]-radius)||(a.x>car.p[0]+radius&&b.x>car.p[0]+radius)||
        (a.z<car.p[2]-radius&&b.z<car.p[2]-radius)||(a.z>car.p[2]+radius&&b.z>car.p[2]+radius);
}
static bool YellowPredictedTrafficClear(Vec3 from,Vec3 to,const YellowTrafficPoint& car,float halfWidth,float begin,float end,bool broadPhase=YellowFastTrafficBounds){
 if(car.indestructible){
  if(broadPhase&&std::isfinite(halfWidth)&&halfWidth>=0&&std::isfinite(car.halfWidth)&&car.halfWidth>=0&&std::isfinite(car.halfLength)&&car.halfLength>=0){
   float hn=mwel_math::Hypot(car.heading[0],car.heading[2]);
   // Preserve the precise function's invalid-heading refusal, even far away.
   if(std::isfinite(hn)&&hn>=.01f&&YellowTrafficBoundsSeparate(from,to,car,car.halfWidth+car.halfLength+2*(halfWidth+.5f)))return true;
  }
  return YellowFixedVolumeClear(from,to,car,halfWidth);
 }
 float a[]={from.x-car.velocity[0]*begin,from.y-car.velocity[1]*begin,from.z-car.velocity[2]*begin};
 float b[]={to.x-car.velocity[0]*end,to.y-car.velocity[1]*end,to.z-car.velocity[2]*end};
 if(broadPhase&&std::isfinite(halfWidth)&&halfWidth>=0&&std::isfinite(car.halfWidth)&&car.halfWidth>=0&&std::isfinite(car.halfLength)&&car.halfLength>=0&&
    YellowTrafficBoundsSeparate({a[0],a[1],a[2]},{b[0],b[1],b[2]},car,halfWidth+std::max(car.halfWidth,car.halfLength)))return true;
 if(mwel_math::Hypot(b[0]-a[0],b[2]-a[2])<.01f){
  if(fabs(a[1]-car.p[1])>3)return true;
  float n=mwel_math::Hypot(car.heading[0],car.heading[2]),core=std::max(0.f,car.halfLength-car.halfWidth);
  float hx=n>.5f?car.heading[0]/n:0,hz=n>.5f?car.heading[2]/n:0;
  return YellowSegmentDistance(a[0],a[2],a[0],a[2],car.p[0]-hx*core,car.p[2]-hz*core,car.p[0]+hx*core,car.p[2]+hz*core)>=halfWidth+car.halfWidth;
 }
 return YellowTrafficCorridor(a,b,&car,1,halfWidth);
}
static float YellowTrafficArrival(float distance,float speed){
 // Acceleration forecast matters when exiting a slow corner. Do not assume
// that a nearly stationary race car remains stationary for the whole preview.
 constexpr float acceleration=6.f;speed=std::max(0.f,std::abs(speed));
 return std::clamp((std::sqrt(speed*speed+2*acceleration*std::max(0.f,distance))-speed)/acceleration,0.f,3.f);
}
