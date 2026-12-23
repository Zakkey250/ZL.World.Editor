#pragma once

struct BayviewSector {
 std::vector<std::array<float,2>> vertices;
 std::vector<unsigned short> visible;
 float x0=FLT_MAX,y0=FLT_MAX,x1=-FLT_MAX,y1=-FLT_MAX;
 bool contains(float x,float y)const{
  if(x<x0||x>x1||y<y0||y>y1)return false;
  bool inside=false;
  for(size_t i=0,j=vertices.size()-1;i<vertices.size();j=i++){
   const auto& a=vertices[i];const auto& b=vertices[j];
   if((a[1]>y)!=(b[1]>y)&&x<(b[0]-a[0])*(y-a[1])/(b[1]-a[1])+a[0])inside=!inside;
  }
  return inside;
 }
};
static std::vector<BayviewSector> bayviewSectors;
static std::array<unsigned short,5535> bayviewPageSource{};
static std::bitset<65536> bayviewVisibleSections;
static std::bitset<65536> bayviewReferencedSections;
static bool bayviewKnownSector=false;

static void LoadBayviewVisibility(){
 if(!zlAssemblyStore||!zlAssemblyStore->bundle().find(51,"environment/bayview-visibility"))return;
 w2source::Cursor input(zlAssemblyStore->read(zlAssemblyStore->find(51,"environment/bayview-visibility")));
 using w2v2disk::need;
 need(input.get<unsigned>()==1,"Bayview source visibility version");
 const auto pages=input.get<unsigned>(),zones=input.get<unsigned>();
 need(pages<=5535&&zones<=2048,"Bayview source visibility counts");
 for(unsigned i=0;i<pages;++i){
  const unsigned id=input.get<unsigned short>(),source=input.get<unsigned short>();
  need(id>=60000&&id<65535&&source&&zlAssemblyStore->pages().count(id),"Bayview visibility page");
  bayviewPageSource[id-60000]=static_cast<unsigned short>(source);
 }
 bayviewSectors.resize(zones);
 for(auto& region:bayviewSectors){
  const auto points=input.get<unsigned>(),sections=input.get<unsigned>();
  need(points>=3&&points<=256&&sections<=4096,"Bayview visibility polygon");
  region.vertices.resize(points);
  for(auto& point:region.vertices){
   point=input.get<std::array<float,2>>();
   const float x=point[0],y=point[1];
   need(std::isfinite(x)&&std::isfinite(y),"Bayview sector position");
   region.x0=std::min(region.x0,x);region.y0=std::min(region.y0,y);
   region.x1=std::max(region.x1,x);region.y1=std::max(region.y1,y);
  }
  region.visible.resize(sections);
  for(auto& id:region.visible){
   id=input.get<unsigned short>();
   bayviewReferencedSections.set(id);
  }
 }
 input.end();Log("BAYVIEW_SOURCE_VISIBILITY pages=%u zones=%u",pages,zones);
}

static void UpdateBayviewVisibility(Vec3 eye){
 static float lastX=FLT_MAX,lastY=FLT_MAX;
 if(eye.x==lastX&&eye.y==lastY)return;
 lastX=eye.x;lastY=eye.y;
 bayviewVisibleSections.reset();bayviewKnownSector=false;
 for(const auto& region:bayviewSectors){
  if(!region.contains(eye.x,eye.y))continue;
  bayviewKnownSector=true;
  for(auto id:region.visible)bayviewVisibleSections.set(id);
 }
}

static bool BayviewSectionVisible(unsigned id){
 if(id<60000||id>=65535||!bayviewKnownSector)return true;
 const unsigned source=bayviewPageSource[id-60000];
 return !bayviewReferencedSections.test(source)||bayviewVisibleSections.test(source);
}
