// Only entered, authored shortcuts get a persistent road cursor. No teleport,
// checkpoint advancement, nearest-future-point search or global AI changes.
struct ShortcutRoad {float p[3],heading[3],width,depth,height;std::vector<std::array<float,3>> points;};
static std::vector<ShortcutRoad> shortcutRoads;
static unsigned shortcutHash=0;
struct ShortcutCursor {unsigned key=0,route=0,point=0;bool active=false,seen=false;float previous[3]{};};
static ShortcutCursor shortcutCursors[16];
static void ResetShortcutCursors(){for(auto& c:shortcutCursors)c={};}
static bool LoadShortcutRoads(unsigned hash){
 if(hash==shortcutHash)return !shortcutRoads.empty();shortcutHash=hash;shortcutRoads.clear();for(auto& c:shortcutCursors)c={};
 char path[MAX_PATH];sprintf_s(path,"%sCourseOverrides\\%08X.shortcut-route.bin",root,hash);FILE* file=nullptr;fopen_s(&file,path,"rb");if(!file)return false;
 unsigned head[4]{};bool ok=fread(head,4,4,file)==4&&head[0]==0x43533257&&head[1]==1&&head[2]==hash&&head[3]<=256;
 if(ok)for(unsigned i=0;i<head[3];++i){ShortcutRoad route{};unsigned n=0;
  if(fread(route.p,4,3,file)!=3||fread(route.heading,4,3,file)!=3||fread(&route.width,4,1,file)!=1||fread(&route.depth,4,1,file)!=1||fread(&route.height,4,1,file)!=1||fread(&n,4,1,file)!=1||n<2||n>2048){ok=false;break;}
  route.points.resize(n);if(fread(route.points.data(),12,n,file)!=n){ok=false;break;}
  for(auto& p:route.points)for(auto x:p)if(!std::isfinite(x)||fabs(x)>100000)ok=false;
  for(unsigned j=0;j<3;++j)if(!std::isfinite(route.p[j])||!std::isfinite(route.heading[j])||fabs(route.p[j])>100000||fabs(route.heading[j])>1.01)ok=false;
  if(!std::isfinite(route.width)||route.width<=0||route.width>10000||!std::isfinite(route.depth)||route.depth<=0||route.depth>10000||!std::isfinite(route.height)||route.height<=0||route.height>10000)ok=false;
  shortcutRoads.push_back(std::move(route));
 }
 if(ok&&fgetc(file)!=EOF)ok=false;fclose(file);if(!ok){shortcutRoads.clear();Log("SHORTCUT_PRIORITY_REFUSED event=%08X malformed=1",hash);return false;}
 Log("SHORTCUT_PRIORITY_LOADED event=%08X roads=%u completion_before_rejoin=1",hash,unsigned(shortcutRoads.size()));return !shortcutRoads.empty();
}
static bool ShortcutTargetImpl(unsigned key,const float* p,const float* forward,float* target){
 if(!loaderActive||*reinterpret_cast<unsigned*>(0x925E90)!=6||!key||!p||!forward||!target)return false;
 for(unsigned j=0;j<3;++j)if(!std::isfinite(p[j])||fabs(p[j])>100000||!std::isfinite(forward[j]))return false;
 unsigned hash=EditorRouteCourseHash();if(!hash||!LoadShortcutRoads(hash))return false;
 auto race=*reinterpret_cast<BYTE**>(0x91E000);if(!race||!race[0x1978]||!race[0x198A])return false;
 unsigned count=*reinterpret_cast<unsigned*>(race+0x1958);if(count>16)return false;unsigned slot=16;
 for(unsigned i=0;i<count;++i){auto info=race+0x18+i*0x194;if(*reinterpret_cast<unsigned*>(info)==key&&!info[0x21]&&!*reinterpret_cast<unsigned*>(info+0x1C)){slot=i;break;}}
 if(slot==16)return false;auto& c=shortcutCursors[slot];if(c.key!=key){c={};c.key=key;}
 // Recovery/teleport invalidates the cursor instead of steering backwards.
 if(c.seen){float dx=p[0]-c.previous[0],dy=p[1]-c.previous[1],dz=p[2]-c.previous[2];if(dx*dx+dy*dy+dz*dz>6400){c.active=false;c.seen=false;}}
 if(!c.active&&c.seen)for(unsigned i=0;i<shortcutRoads.size();++i){auto& road=shortcutRoads[i];
  float before=(c.previous[0]-road.p[0])*road.heading[0]+(c.previous[2]-road.p[2])*road.heading[2];
  float after=(p[0]-road.p[0])*road.heading[0]+(p[2]-road.p[2])*road.heading[2];
  float lateral=fabs((p[0]-road.p[0])*road.heading[2]-(p[2]-road.p[2])*road.heading[0]);
  if(before<=0&&after>=0&&after-before<30&&lateral<=road.width*.5f&&fabs(p[1]-road.p[1])<=road.height*.5f&&forward[0]*road.heading[0]+forward[2]*road.heading[2]>.25f){c.active=true;c.route=i;c.point=1;Log("SHORTCUT_PRIORITY_ENTER racer=%u road=%u event=%08X",slot,i,hash);break;}
 }
 memcpy(c.previous,p,12);c.seen=true;if(!c.active)return false;auto& road=shortcutRoads[c.route];
 for(unsigned visits=0;visits<8;++visits){auto& point=road.points[c.point];auto& prior=road.points[c.point-1];
  float dx=p[0]-point[0],dz=p[2]-point[2],x=point[0]-prior[0],z=point[2]-prior[2],square=x*x+z*z;
  bool arrived=dx*dx+dz*dz<=25&&fabs(p[1]-point[1])<3;
  bool passed=square>.01f&&dx*x+dz*z>=0&&fabs(dx*z-dz*x)/sqrtf(square)<10&&fabs(p[1]-point[1])<3;
  if(!arrived&&!passed)break;if(++c.point==road.points.size()){c.active=false;Log("SHORTCUT_PRIORITY_EXIT racer=%u road=%u rejoin=1",slot,c.route);return false;}
 }
 memcpy(target,road.points[c.point].data(),12);return true;
}
#pragma comment(linker,"/EXPORT:W2MW_ShortcutTargetV1=_W2MW_ShortcutTargetV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_ShortcutTargetV1(unsigned key,const float* p,const float* forward,float* target){
 __try{return ShortcutTargetImpl(key,p,forward,target);}__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
