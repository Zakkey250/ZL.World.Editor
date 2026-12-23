#pragma once
// Bound horizontal displacement on the same committed CP leg. A car which
// falls through/outside the world must not become unrecoverable merely by
// falling farther below its route. The destination, not the stranded body's
// height, owns the authored deck; ground, full pose and continuation checks
// remain mandatory at the caller. This never advances CP/lap progress.
static bool NeoRespawnDistanceAllowed(mwneo::Point from,Vec3 candidate){
 return mwneo::Finite(from)&&mwneo::Finite({candidate.x,candidate.y,candidate.z})&&
    mwneo::LengthXZ(mwneo::Sub(from,{candidate.x,candidate.y,candidate.z}))<=220.f;
}
// Reject a respawn inside a post, above another deck, or on unsupported tyres.
// Check the entire rectangle, including its interior, then a forward exit.
static bool NeoRespawnPoseClear(const CollisionWorld& world,const mwneo::Vehicle& v,Vec3 p,mwneo::Point heading){
 auto h=mwneo::UnitXZ(heading);if(mwneo::LengthXZ(h)<.9f)return false;
 float halfLength=v.halfLength+.4f,halfWidth=v.halfWidth+.3f;
 Vec3 back{p.x-h.x*halfLength,p.y,p.z-h.z*halfLength},front{p.x+h.x*halfLength,p.y,p.z+h.z*halfLength};
 if(!YellowWallCorridor(world,back,front,halfWidth))return false;
 for(float part:{-v.halfLength*.7f,0.f,v.halfLength*.7f})for(float side:{-v.halfWidth,0.f,v.halfWidth}){
  Vec3 tyre{p.x+h.x*part-h.z*side,p.y,p.z+h.z*part+h.x*side},surface;
  if(!YellowAimGround(world,tyre,p.y,.75f,surface)||fabs(surface.y-p.y)>.5f)return false;
 }
 Vec3 exit{p.x+h.x*8,p.y,p.z+h.z*8};
 return YellowLineSupported(world,p,exit,halfWidth,.75f);
}
// A clear parking rectangle and eight-metre exit are not sufficient: repeated
// placements can migrate sideways onto a lane with no usable continuation.
// Require a supported same-CP plan before invoking the native placement.
static bool NeoRespawnContinuation(const CollisionWorld& world,const mwneo::Vehicle& v,Vec3 surface,mwneo::Point heading,
 const std::vector<YellowRecoveryPoint>& road,float station,float preferred){
 float p[]={surface.x,surface.y,surface.z},h[]={heading.x,heading.y,heading.z};YellowRacingLine continuation;
 float remaining=road.back().station-station;
 if(remaining<16){
  // Very short CP tails cannot meet the lattice's sixteen-metre minimum.
  // Still validate the actual body arc to the pending CP/finish; a close,
  // aligned endpoint retains the caller's checked eight-metre forward exit.
  Vec3 aim{};if(!YellowLineSample(road,road.back().station,aim))return false;
  if(remaining<4&&fabs(preferred)<2)return NeoRespawnPoseClear(world,v,surface,heading);
  continuation.points=road;
  return YellowLineArc(world,continuation,station,p,h,aim,v.halfWidth,nullptr,0,0,std::min(12.f,remaining),nullptr,NeoRouteTolerance,v.halfLength);
 }
 if(!YellowOptimizeLine(world,road,station,p,h,0,v.halfWidth,preferred,nullptr,continuation,nullptr,0,true,0,true,NeoLaneExtent))return false;
 float required=std::min(32.f,road.back().station-station);
 if(required<6||continuation.points.back().station-station<required-.01f)return false;
 Vec3 aim{};
 if(!YellowLineSample(continuation.points,station+std::min(18.f,required),aim))return false;
 return YellowLineArc(world,continuation,station,p,h,aim,v.halfWidth,nullptr,0,0,std::min(12.f,required),nullptr,3.5f,v.halfLength);
}
