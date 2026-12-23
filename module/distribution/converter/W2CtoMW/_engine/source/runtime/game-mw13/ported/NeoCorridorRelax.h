#pragma once
#include <algorithm>
#include <cmath>
// World-space elastic line. Authored stations retain their ordering, but do
// not pull the car back towards a wavy centreline. The caller must validate
// every move against the supported deck, full body corridor, gates and traffic.
template<class Points> static float NeoCorridorEnergyRange(const Points& points,unsigned first,unsigned last){
 float cost=0;
 for(unsigned i=std::max(1u,first);i<=last&&i<points.size();++i){
  float dx=points[i].p[0]-points[i-1].p[0],dz=points[i].p[2]-points[i-1].p[2],length=mwel_math::Hypot(dx,dz);
  cost+=length;
  if(i>1){float ax=points[i-1].p[0]-points[i-2].p[0],az=points[i-1].p[2]-points[i-2].p[2],before=mwel_math::Hypot(ax,az);
   if(length>.1f&&before>.1f)cost+=600.f*std::max(0.f,2.f*(1.f-(ax*dx+az*dz)/(before*length)))/std::max(1.f,(before+length)*.5f);
  }
 }
 return cost;
}
template<class Points> static float NeoCorridorEnergy(const Points& points){return NeoCorridorEnergyRange(points,1,unsigned(points.size()));}
template<class Points,class Accept> static void NeoRelaxCorridor(Points& points,Accept&& accept){
 if(points.size()<3)return;
 for(unsigned pass=0;pass<12;++pass){
  unsigned radius=pass<4?3:pass<8?2:1;float largest=0;
  // Alternating sweeps avoid a persistent left/right bias from update order.
  for(unsigned step=1;step+1<points.size();++step){
   unsigned i=pass%2?unsigned(points.size()-1)-step:step;
   unsigned a=i>radius?i-radius:0,c=std::min(unsigned(points.size()-1),i+radius);
   float span=points[c].station-points[a].station;if(span<.01f)continue;
   float t=(points[i].station-points[a].station)/span;
   float dx=.5f*(points[a].p[0]+t*(points[c].p[0]-points[a].p[0])-points[i].p[0]);
   float dz=.5f*(points[a].p[2]+t*(points[c].p[2]-points[a].p[2])-points[i].p[2]);
   // Keep the authored progress coordinate locally meaningful. Flatten in
   // the transverse direction rather than sliding knots along the road.
   float tx=points[i+1].p[0]-points[i-1].p[0],tz=points[i+1].p[2]-points[i-1].p[2],tn=mwel_math::Hypot(tx,tz);
   if(tn<.1f)continue;float nx=-tz/tn,nz=tx/tn,normalMove=dx*nx+dz*nz;dx=normalMove*nx;dz=normalMove*nz;
   float move=mwel_math::Hypot(dx,dz);if(move<.005f)continue;
   float scale=std::min(1.f,2.f/move);dx*=scale;dz*=scale;
   float before=NeoCorridorEnergyRange(points,i,i+2);
   auto old=points[i];points[i].p[0]+=dx;points[i].p[2]+=dz;
   float next=NeoCorridorEnergyRange(points,i,i+2);auto candidate=points[i];points[i]=old;
   if(next>=before-.0001f||!accept(i,candidate.p))continue;
   points[i]=candidate;largest=std::max(largest,mwel_math::Hypot(dx,dz));
  }
  if(pass>=8&&largest<.01f)break;
 }
}
