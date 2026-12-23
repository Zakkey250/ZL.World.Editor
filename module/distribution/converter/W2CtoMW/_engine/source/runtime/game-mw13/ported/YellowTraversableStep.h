#pragma once
// The event-owned NeoAI may traverse a supported road step. CustomAI and other
// users retain their original wall policy unless a query explicitly opts in.
static thread_local bool yellowTraversableSteps=false;
static thread_local bool yellowTerrainDrops=false;
static thread_local float yellowDropFloorRange=16.f;
struct YellowTerrainDropScope {
 bool previous;float previousRange;
 explicit YellowTerrainDropScope(bool enabled,float range=16.f):previous(yellowTerrainDrops),previousRange(yellowDropFloorRange){yellowTerrainDrops=enabled;yellowDropFloorRange=std::clamp(range,1.f,48.f);}
 ~YellowTerrainDropScope(){yellowTerrainDrops=previous;yellowDropFloorRange=previousRange;}
};
struct YellowTraversableStepScope {
 bool previous;
 explicit YellowTraversableStepScope(bool enabled=true):previous(yellowTraversableSteps){yellowTraversableSteps=enabled;}
 ~YellowTraversableStepScope(){yellowTraversableSteps=previous;}
 YellowTraversableStepScope(const YellowTraversableStepScope&)=delete;
};
static bool YellowSupportedStepFace(const CollisionWorld& world,unsigned index,Vec3 from,Vec3 to,float clearance){
 const auto& triangle=world.triangles[index];
 auto edge1=Vec3{triangle.p[1].x-triangle.p[0].x,triangle.p[1].y-triangle.p[0].y,triangle.p[1].z-triangle.p[0].z};
 auto edge2=Vec3{triangle.p[2].x-triangle.p[0].x,triangle.p[2].y-triangle.p[0].y,triangle.p[2].z-triangle.p[0].z};
 Vec3 normal{edge1.y*edge2.z-edge1.z*edge2.y,edge1.z*edge2.x-edge1.x*edge2.z,edge1.x*edge2.y-edge1.y*edge2.x};
 float square=normal.x*normal.x+normal.y*normal.y+normal.z*normal.z;
 if(square<1e-8f||normal.y*normal.y>square*.25f)return false;
 float dx=to.x-from.x,dz=to.z-from.z,length=std::hypot(dx,dz);if(length<.01f)return false;
 float denominator=normal.x*dx+normal.z*dz;
 float t;
 if(std::abs(denominator)>.0001f)t=(normal.x*(triangle.p[0].x-from.x)+normal.z*(triangle.p[0].z-from.z))/denominator;
 else{float x=(triangle.p[0].x+triangle.p[1].x+triangle.p[2].x)/3,z=(triangle.p[0].z+triangle.p[1].z+triangle.p[2].z)/3;t=((x-from.x)*dx+(z-from.z)*dz)/(length*length);}
 t=std::clamp(t,0.f,1.f);
 float expected=from.y+(to.y-from.y)*t-clearance;
 float top=std::max({triangle.p[0].y,triangle.p[1].y,triangle.p[2].y});
 // Broad walls extending below a bridge deck can have a low exposed lip.
 // Their absolute height is irrelevant: prove supported floor on both sides
 // and require the face's top to be that floor, not a post above the road.
 RayHit floors[2];unsigned side=0;
 for(float offset:{-1.f,1.f}){
  float x=from.x+dx*t+dx/length*offset,z=from.z+dz*t+dz/length*offset;
  auto& floor=floors[side++];
  if(!world.Ray({x,expected+1.1f,z},{x,expected-(yellowTerrainDrops?yellowDropFloorRange:1.1f),z},floor,true)||std::abs(floor.normal.y)<.4f)return false;
 }
 const float low=std::min(floors[0].point.y,floors[1].point.y),high=std::max(floors[0].point.y,floors[1].point.y);
 const float drop=yellowTerrainDrops?yellowDropFloorRange:.9f;
 return high-low<=drop&&top-low<=drop&&std::abs(top-high)<=.12f;
}
// Only downward support from the departure deck is eligible. This does not
// ground the vehicle, choose a different route, or change native progress.
static bool YellowDropSupport(const CollisionWorld& world,Vec3 point,float nx,float nz,float width,float departureFloor,RayHit& center,bool& lower){
 lower=false;
 for(float side:{-width,0.f,width}){
  RayHit hit;float x=point.x+nx*side,z=point.z+nz*side;
  if(!world.Ray({x,departureFloor+1.f,z},{x,departureFloor-yellowDropFloorRange,z},hit,true)||std::abs(hit.normal.y)<.4f)return false;
  if(hit.point.y<departureFloor-.9f)lower=true;
  if(side==0)center=hit;
 }
 return true;
}
