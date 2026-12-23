#pragma once

// Extend only queries that actually touch added geometry. MW retains ownership
// of its allocations and of the native scenery, barriers and ground polygons.
static bool (__thiscall* stockGround)(void*,void*,const Vec3*);
static bool (__thiscall* stockDispatch)(void*,void*,const Vec3*,unsigned);
static bool (__thiscall* stockRay)(void*,void*,const Vec3*,const Vec3*);
static bool __fastcall CityGround(void* self,void*,void* cache,const Vec3* p){
 auto& flags=*reinterpret_cast<unsigned*>(static_cast<BYTE*>(self)+48);
 const unsigned original=flags;
 if(p && NativeGround(self,nullptr,cache,p))return true;
 flags=original;
 return stockGround(self,cache,p);
}
static bool __fastcall CityDispatch(void* self,void*,void* cache,const Vec3* p,unsigned flags){
 auto& state=*reinterpret_cast<unsigned*>(static_cast<BYTE*>(self)+48);
 const unsigned original=state;
 if(p && NativeGround(self,nullptr,cache,p))return true;
 state=original;
 return stockDispatch(self,cache,p,flags);
}
static bool __fastcall CityRay(void* self,void*,void* cache,const Vec3* a,const Vec3* b){
 auto& flags=*reinterpret_cast<unsigned*>(static_cast<BYTE*>(self)+48);
 const unsigned original=flags;
 if(a&&b&&NativeWorldRay(self,nullptr,cache,a,b))return true;
 flags=original;
 return stockRay(self,cache,a,b);
}

static void CityWalls(Vec3 center,float r,std::vector<NativeBarrier>& walls){
 std::vector<unsigned> candidates;
 collision.QueryBox({center.x-r,center.y-4,center.z-r},{center.x+r,center.y+4,center.z+r},candidates,true);
 for(auto id:candidates){
  NativeWallGeometry span;
  if(ClipNativeWall(collision.triangles[id],center.y-4,center.y+4,span))
   walls.push_back({{span.a.x,span.bottom,span.a.z},512,{span.b.x,span.top,span.b.z},1/std::sqrt(span.lengthSquared),{0,0}});
 }
}
static void CityFloors(void* self,unsigned flags){
 if(!(flags&8))return;
 auto data=static_cast<BYTE*>(self);
 const auto center=*reinterpret_cast<Vec3*>(data+32);float radius=*reinterpret_cast<float*>(data+44);
 if(!std::isfinite(radius))return;
 radius=std::clamp(radius+5,15.f,100.f);
 auto& floors=barrierCaches[self];
 collision.QueryBox({center.x-radius,center.y-radius,center.z-radius},{center.x+radius,center.y+radius,center.z+radius},floors.candidates,false);
 floors.floors.clear();
 for(auto id:floors.candidates){const auto& t=collision.triangles[id];if(t.wall)continue;
  auto a=t.p[0],b=t.p[1],c=t.p[2];
  if(std::max({a.x,b.x,c.x})<center.x-radius||std::min({a.x,b.x,c.x})>center.x+radius||
     std::max({a.y,b.y,c.y})<center.y-radius||std::min({a.y,b.y,c.y})>center.y+radius||
     std::max({a.z,b.z,c.z})<center.z-radius||std::min({a.z,b.z,c.z})>center.z+radius)continue;
  if(Cross(Sub(b,a),Sub(c,a)).y<0)std::swap(b,c);
  AddNativeFloor(floors,a,b,c,Surface(t));
 }
 if(floors.floors.empty())return;
 // The decoder reads the input vector's begin/end at +4/+8. Its output
 // is a separate engine-owned object with pooled storage at +0x10.
 struct PolygonRange {void* owner; NativePolygon** first; NativePolygon** end; NativePolygon** limit;};
 auto& polygons=*reinterpret_cast<PolygonRange*>(data+60);
 const size_t nativeCount=polygons.first?size_t(polygons.end-polygons.first):0;
 reinterpret_cast<void(__thiscall*)(void*,unsigned)>(0x77FDF0)(&polygons,unsigned(nativeCount+floors.floors.size()));
 for(auto& floor:floors.floors){
  floor.polygon.geometry=&floor.geometry;
  NativePolygon* poly=&floor.polygon;
  reinterpret_cast<void(__thiscall*)(void*,void*)>(0x7822C0)(&polygons,&poly);
 }
 const PolygonRange added{polygons.owner,polygons.first+nativeCount,polygons.end,polygons.end};
 reinterpret_cast<void(__thiscall*)(void*,const void*,const Vec3*,float,void*)>(0x787710)(nullptr,&added,&center,radius,data+92);
}
