#pragma once
template<class Segments>
static bool YellowBarrierSegmentsClear(const Segments& nearbyWalls,Vec3 from,Vec3 to,float halfWidth,bool allowExistingContact=false,float padding=.2f,const Vec3* bodyCenter=nullptr,bool triangleFootprint=false){
 auto distance=[](Vec3 p,Vec3 a,Vec3 b){float dx=b.x-a.x,dz=b.z-a.z,s=dx*dx+dz*dz;if(s<.0001f)return mwel_math::Hypot(p.x-a.x,p.z-a.z);float t=std::clamp(((p.x-a.x)*dx+(p.z-a.z)*dz)/s,0.f,1.f);return mwel_math::Hypot(p.x-a.x-t*dx,p.z-a.z-t*dz);};
 const float margin=halfWidth+padding,dx=to.x-from.x,dz=to.z-from.z;
 // Extra execution reserve is not proof of existing physical contact.
 // Only the opt-in corner reserve uses these stricter finite-endpoint rules;
 // original callers with .025 m corner padding retain their existing policy.
 const bool reservedCorner=bodyCenter&&halfWidth<=.1f&&padding>.02501f;
 const float contactMargin=halfWidth+(reservedCorner?.025f:padding);
 Vec3 low{std::min(from.x,to.x),0,std::min(from.z,to.z)},high{std::max(from.x,to.x),0,std::max(from.z,to.z)};
 if(allowExistingContact&&bodyCenter){low.x=std::min(low.x,bodyCenter->x);low.z=std::min(low.z,bodyCenter->z);high.x=std::max(high.x,bodyCenter->x);high.z=std::max(high.z,bodyCenter->z);}
 for(const auto& wall:nearbyWalls){const auto a=wall.first,b=wall.second;
  // Exact broad phase: finite segments farther apart than the complete
  // corridor padding cannot cross or graze. Retain inclusive edge contacts.
  if(std::max(a.x,b.x)<low.x-margin||std::min(a.x,b.x)>high.x+margin||
     std::max(a.z,b.z)<low.z-margin||std::min(a.z,b.z)>high.z+margin)continue;
  float wx=b.x-a.x,wz=b.z-a.z,det=dx*wz-dz*wx;
  float wallSquare=wx*wx+wz*wz;
  auto interior=[&](Vec3 p){float u=(p.x-a.x)*wx+(p.z-a.z)*wz;return u>=0&&u<=wallSquare;};
  const bool parallelInterior=!reservedCorner||(interior(from)&&interior(to));
  // A triangle's vertical edge projects to its other edges' endpoint. It is
  // already covered there, and must not add a separate circular obstacle.
  if(triangleFootprint&&wx*wx+wz*wz<.0001f)continue;
  // A body corner may graze across the wall plane by a few centimetres
  // while the car centre stays on the road. Do not brake for that tangential
  // scrape; a transverse impact or deeper penetration still blocks the arc.
  if(allowExistingContact&&bodyCenter&&halfWidth<=.1f){
   float wallLength=mwel_math::Hypot(wx,wz),travel=mwel_math::Hypot(dx,dz);
   if(parallelInterior&&wallLength>=4&&travel>.01f&&fabs(det)<=wallLength*travel*.12f){
    float centerSide=wx*(bodyCenter->z-a.z)-wz*(bodyCenter->x-a.x);
    float sign=centerSide>0?1.f:-1.f;
    float oldSide=sign*(wx*(from.z-a.z)-wz*(from.x-a.x))/wallLength;
    float newSide=sign*(wx*(to.z-a.z)-wz*(to.x-a.x))/wallLength;
    if(fabs(centerSide)/wallLength>.2f&&std::min(oldSide,newSide)>=-.12f)continue;
   }
  }
  if(allowExistingContact&&bodyCenter&&wx*wx+wz*wz>.0001f){
   float centerSide=wx*(bodyCenter->z-a.z)-wz*(bodyCenter->x-a.x);
   float oldSide=wx*(from.z-a.z)-wz*(from.x-a.x),newSide=wx*(to.z-a.z)-wz*(to.x-a.x);
   // A body corner can already protrude through a barrier after contact.
   // It may return toward its centre's side, never enter the other side.
   float ex=from.x-bodyCenter->x,ez=from.z-bodyCenter->z,den=ex*wz-ez*wx;
   if(centerSide*oldSide<0&&fabs(den)>.0001f){
    float u=((a.x-bodyCenter->x)*ez-(a.z-bodyCenter->z)*ex)/den;
    if(u>=0&&u<=1){if(centerSide*(newSide-oldSide)>0)continue;return false;}
   }
  }
  if(fabs(det)>.0001f){float t=((a.x-from.x)*wz-(a.z-from.z)*wx)/det,u=((a.x-from.x)*dz-(a.z-from.z)*dx)/det;if(t>.02f&&t<=1&&u>=0&&u<=1)return false;}
  // A shallow side scrape is not a closed road. The centre sweep includes
  // 0.35 m body reserve plus padding; permit that reserve to overlap a long
  // parallel wall, without permitting a crossing or an end-on post impact.
  // Only contact-aware execution/planning opts in; strict placement checks
  // retain their full clearance. Signed distance bounds penetration along
  // the whole straight step, including at triangle seams.
  if(allowExistingContact){
   float wallLength=mwel_math::Hypot(wx,wz),travel=mwel_math::Hypot(dx,dz);
   if(parallelInterior&&wallLength>=4&&travel>.01f&&fabs(det)<=wallLength*travel*.12f){
    float oldSide=(wx*(from.z-a.z)-wz*(from.x-a.x))/wallLength;
    float newSide=(wx*(to.z-a.z)-wz*(to.x-a.x))/wallLength;
    float reserve=bodyCenter?.12f:.5f;
    float core=std::max(.01f,halfWidth-reserve);
    if(oldSide*newSide>0&&std::min(fabs(oldSide),fabs(newSide))>=core)continue;
   }
  }
  // A body corner already grazing a continuous wall can move alongside its
  // next triangle. Finite edge distance at a mesh seam otherwise treats the
  // next triangle as a new obstacle and prevents every escape manoeuvre.
  // Limit this to point sweeps on the body's own side; full-width centre
  // corridors and crossings retain their normal collision rules.
  if(allowExistingContact&&bodyCenter&&halfWidth<=.1f&&wx*wx+wz*wz>.0001f){
   float oldSide=wx*(from.z-a.z)-wz*(from.x-a.x),newSide=wx*(to.z-a.z)-wz*(to.x-a.x);
   float centerSide=wx*(bodyCenter->z-a.z)-wz*(bodyCenter->x-a.x),length=mwel_math::Hypot(wx,wz);
   if(centerSide*oldSide>=0&&centerSide*newSide>0&&fabs(oldSide)/length<contactMargin&&
      (!reservedCorner||distance(from,a,b)<contactMargin)&&fabs(newSide)>=fabs(oldSide)-length*.005f)continue;
  }
  const float initial=distance(from,a,b),final=distance(to,a,b);if(initial<contactMargin&&final>initial+.25f)continue;
  if(allowExistingContact&&initial<contactMargin&&final>=initial-.02f)continue;
  // Once an endpoint blocks the sweep, further distance tests cannot change
  // the answer. Keep std::min's original NaN behavior for malformed inputs.
  float minimum=std::min(initial,final);if(minimum<margin)return false;
  minimum=std::min(minimum,distance(a,from,to));if(minimum<margin)return false;
  if(std::min(minimum,distance(b,from,to))<margin)return false;
 }return true;
}
