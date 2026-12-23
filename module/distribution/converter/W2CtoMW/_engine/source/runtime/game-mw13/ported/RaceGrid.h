#pragma once
// CGcn stores a DWORD cell number. MW's loader narrowed it to WORD, which
// wraps the expanded 288*256 grid. Keep the native allocator, records and
// consumers; widen only the load that indexes the native pointer table.
static bool InstallRaceGridCompatibility(){
 auto site=reinterpret_cast<BYTE*>(0x76D010);
 const BYTE guard[]={0x0F,0xB7,0x50,0x04,0x8B,0x3D,0xA8,0x38,0x9B,0x00,0x8B,0x7F,0x20,0x89,0x04,0x97};
 if(memcmp(site,guard,sizeof(guard))){Log("RACE_GRID_REFUSED load guard");return false;}
 const BYTE widened[]={0x8B,0x50,0x04,0x90}; // mov edx,[eax+4]; nop
 DWORD old=0;if(!VirtualProtect(site,sizeof(widened),PAGE_EXECUTE_READWRITE,&old)){Log("RACE_GRID_REFUSED protection");return false;}
 memcpy(site,widened,sizeof(widened));DWORD ignored=0;VirtualProtect(site,sizeof(widened),old,&ignored);
 FlushInstructionCache(GetCurrentProcess(),site,sizeof(widened));
 Log("RACE_GRID_CELL_INDEX_ACTIVE address=0076D010 source_bits=32 native_allocation=1");return true;
}
static void TraceRaceGridImpl(){
 static void* lastTable=nullptr;static DWORD last=0;DWORD now=GetTickCount();if(now-last<3000)return;last=now;
 auto grid=*reinterpret_cast<BYTE**>(0x9B38A8);if(!grid)return;
 unsigned rows=*reinterpret_cast<unsigned*>(grid+24),columns=*reinterpret_cast<unsigned*>(grid+28);
 if(!rows||!columns||rows>1024||columns>1024)return;
 auto table=*reinterpret_cast<BYTE***>(grid+32);if(!table||table==lastTable)return;
 unsigned present=0,high=0,mismatch=0,maxId=0;
 for(unsigned i=0;i<rows*columns;++i){auto row=table[i];if(!row)continue;unsigned id=*reinterpret_cast<unsigned*>(row+4);++present;if(id>=65536)++high;if(id!=i)++mismatch;maxId=std::max(maxId,id);}
 lastTable=table;Log("RACE_GRID_LOADED rows=%u columns=%u records=%u high_cells=%u slot_mismatch=%u max_cell=%u",rows,columns,present,high,mismatch,maxId);
}
static void TraceRaceProgressImpl(){
 static DWORD last=0;DWORD now=GetTickCount();if(now-last<3000)return;last=now;
 auto race=*reinterpret_cast<BYTE**>(0x91E000);if(!race||*reinterpret_cast<unsigned*>(race+0x1960)!=1)return;
 unsigned count=*reinterpret_cast<unsigned*>(race+0x1958);if(count>16)return;
 for(unsigned i=0;i<count;++i){auto r=race+0x18+i*0x194;
  Log("RACE_PROGRESS racer=%u checkpoints=%d laps=%d finished=%u distance=%.1f next_distance=%.1f",i,*reinterpret_cast<int*>(r+0x2C),*reinterpret_cast<int*>(r+0x28),r[0x21],*reinterpret_cast<float*>(r+0xFC),*reinterpret_cast<float*>(r+0xF8));
 }
}
static void TraceRaceGrid(){__try{TraceRaceGridImpl();TraceRaceProgressImpl();}__except(EXCEPTION_EXECUTE_HANDLER){Log("RACE_GRID_AUDIT_FAULT code=%08X",GetExceptionCode());}}
// Observe native route generation only; do not recalculate a started race or
// clear its error flag. A new career race must succeed in its ordinary setup.
static bool raceRouteTracing=false;
static int raceRouteSectionIndex=-1;
#include "RouteSectionCode.h"
// MW gives each shortcut a byte group ID (255 is the sentinel), but its
// section solver reserves only 28 filter bytes on the stack. Imported editor
// courses can exceed that capacity. Retain the native algorithm and SEH frame;
// relocate both filter accesses to a complete byte-ID table.
static BYTE raceShortcutFilter[256];
static void* MakeExpandedRouteSection(){
 if(memcmp(reinterpret_cast<void*>(0x5FE840),RouteSectionOriginal,sizeof(RouteSectionOriginal))){Log("ROUTE_FILTER_REFUSED section_guard");return nullptr;}
 auto code=static_cast<BYTE*>(VirtualAlloc(nullptr,sizeof(RouteSectionCode),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));if(!code)return nullptr;
 memcpy(code,RouteSectionCode,sizeof(RouteSectionCode));
 for(auto& r:RouteSectionCalls)*reinterpret_cast<unsigned*>(code+r.offset)=r.target-unsigned(code+r.offset+4);
 for(auto off:RouteSectionBuffers)*reinterpret_cast<unsigned*>(code+off)=unsigned(raceShortcutFilter);
 DWORD old=0;if(!VirtualProtect(code,sizeof(RouteSectionCode),PAGE_EXECUTE_READ,&old)){VirtualFree(code,0,MEM_RELEASE);return nullptr;}
 FlushInstructionCache(GetCurrentProcess(),code,sizeof(RouteSectionCode));return code;
}
static unsigned EditorRouteCourseHash();
// GBarrier is a 2D navigation line. Imported shop/garage doors are physical
// scenery, not an authored race closure: their old planar footprint can cut
// an expanded-world road even though the car can drive through that road.
// Exclude only this group for validated editor courses. Other event walls,
// physical collisions, checkpoints and native route generation stay native.
static bool(__thiscall* raceBarrierCrossOriginal)(void*,void*,BYTE*);
static bool __fastcall RaceBarrierCross(void* self,void*,void* segment,BYTE* barrier){
 if(barrier&&*reinterpret_cast<unsigned*>(barrier+20)==0x87DE8337){
  unsigned course=EditorRouteCourseHash();
  if(course){static unsigned logged=0;if(logged!=course){logged=course;Log("EDITOR_ROUTE_DOOR_FILTER event=%08X physical_collision_preserved=1",course);}return false;}
 }
 bool blocked=raceBarrierCrossOriginal(self,segment,barrier);

 return blocked;
}
static void(__thiscall* raceNavOriginal)(void*,float*,float*,int,float);
static double(__thiscall* raceSectionOriginal)(void*,float*,float*,int,int);
struct RaceNavSeed {void* self;float p[3],d[3];int lane;float width;};
static RaceNavSeed raceNavSeeds[16];static unsigned raceNavSeedCount=0;
static void __fastcall RaceNavTrace(void* self,void*,float* p,float* d,int lane,float width){
 if(raceRouteTracing&&raceNavSeedCount<16){bool found=false;for(unsigned i=0;i<raceNavSeedCount;++i)found|=raceNavSeeds[i].self==self;if(!found){auto& seed=raceNavSeeds[raceNavSeedCount++];seed.self=self;memcpy(seed.p,p,12);memcpy(seed.d,d,12);seed.lane=lane;seed.width=width;}}
 raceNavOriginal(self,p,d,lane,width);static unsigned navTraces=0;if(raceRouteTracing&&navTraces++<2000)Log("RACE_ROUTE_NAV at=%.3f,%.3f,%.3f direction=%.5f,%.5f,%.5f valid=%u segment=%d node=%d filter=%u",p[0],p[1],p[2],d[0],d[1],d[2],*((BYTE*)self+0x50),*(short*)((BYTE*)self+0x8E),*(signed char*)((BYTE*)self+0x8C),*((BYTE*)self+0x51));
}
static int(__thiscall* racePathOriginal)(void*,float*,float*,void*);
static int NativeRouteSearch(void* self,float* p,float* d,void* options){
 int result=racePathOriginal(self,p,d,options);
 // Edited gates may meet a directional junction from the reverse side.
 // Retry the native search with the opposite arrival heading; require its
 // real route result and retain ordinary failure handling if both fail.
 if(!result&&raceRouteTracing&&d&&EditorRouteCourseHash()){float arrival[3]={-d[0],-d[1],-d[2]};result=racePathOriginal(self,p,arrival,options);Log("EDITOR_ROUTE_ARRIVAL_RETRY section=%d result=%d native_path_search=1",raceRouteSectionIndex,result);}
 if(!result&&raceRouteTracing&&d&&EditorRouteCourseHash()){
  char config[MAX_PATH];sprintf_s(config,"%sCourseOverrides\\%08X.opponents.ini",root,EditorRouteCourseHash());
  if(GetPrivateProfileIntA("AI","YellowRoute",0,config))for(unsigned i=0;i<raceNavSeedCount;++i)if(raceNavSeeds[i].self==self){
   auto seed=raceNavSeeds[i];float departure[3]={-seed.d[0],-seed.d[1],-seed.d[2]},arrival[3]={-d[0],-d[1],-d[2]};
   raceNavOriginal(self,seed.p,departure,seed.lane,seed.width);
   result=racePathOriginal(self,p,d,options);if(!result)result=racePathOriginal(self,p,arrival,options);
   Log("EDITOR_ROUTE_DEPARTURE_RETRY section=%d result=%d native_path_search=1",raceRouteSectionIndex,result);
   if(!result){raceNavOriginal(self,seed.p,seed.d,seed.lane,seed.width);racePathOriginal(self,p,d,options);}break;
  }
 }

 static unsigned pathTraces=0;if(raceRouteTracing&&pathTraces++<2000)Log("RACE_ROUTE_PATH result=%d state=%u count=%u nav=%u segment=%d node=%d goal=%.3f,%.3f,%.3f direction=%.4f,%.4f,%.4f",result,*(unsigned*)((BYTE*)self+0x78),*(unsigned*)((BYTE*)self+0x2E0),*((BYTE*)self+0x50),*(short*)((BYTE*)self+0x8E),*(signed char*)((BYTE*)self+0x8C),p[0],p[1],p[2],d[0],d[1],d[2]);

 return result;
}

struct YellowNavPoint {float p[3],d[3];};
static std::vector<std::vector<YellowNavPoint>> yellowNavLegs;
static unsigned yellowNavHash=0;
static bool LoadYellowNavigation(unsigned hash){
 if(yellowNavHash==hash)return !yellowNavLegs.empty();
 yellowNavHash=hash;yellowNavLegs.clear();
 char config[MAX_PATH],file[MAX_PATH];sprintf_s(config,"%sCourseOverrides\\%08X.opponents.ini",root,hash);
 if(!GetPrivateProfileIntA("AI","YellowRoute",0,config))return false;
 sprintf_s(file,"%sCourseOverrides\\%08X.ai-route.bin",root,hash);
 FILE* f=nullptr;fopen_s(&f,file,"rb");if(!f)return false;
 unsigned header[4]{};bool ok=fread(header,4,4,f)==4&&header[0]==0x49413257&&header[1]==1&&header[2]==hash&&header[3]>0&&header[3]<=257;
 std::vector<std::vector<YellowNavPoint>> legs;
 if(ok)for(unsigned i=0;i<header[3];++i){
  unsigned n=0;if(fread(&n,4,1,f)!=1||!n||n>256){ok=false;break;}
  std::vector<YellowNavPoint> points(n);if(fread(points.data(),sizeof(YellowNavPoint),n,f)!=n){ok=false;break;}
  for(auto& point:points)for(unsigned j=0;j<3;++j)if(!std::isfinite(point.p[j])||fabs(point.p[j])>100000||!std::isfinite(point.d[j])||fabs(point.d[j])>1.01f)ok=false;
  if(!ok)break;legs.push_back(std::move(points));
 }
 if(ok&&fgetc(f)!=EOF)ok=false;fclose(f);
 if(!ok){Log("YELLOW_NAVIGATION_REFUSED invalid_sidecar event=%08X",hash);return false;}
 yellowNavLegs=std::move(legs);Log("YELLOW_NAVIGATION_LOADED event=%08X legs=%u original_CP_order=1 GPS=0",hash,unsigned(yellowNavLegs.size()));return true;
}
// Green geometry belongs to direct driving, never to native road-section searches.
static unsigned yellowNativeInitHash=0;static bool yellowNativeInitOK=false;
static std::vector<std::vector<YellowNavPoint>> yellowNativeInitLegs;
static bool LoadYellowNativeInit(unsigned hash){
 if(yellowNativeInitHash==hash)return yellowNativeInitOK;
 yellowNativeInitHash=hash;yellowNativeInitOK=false;yellowNativeInitLegs.clear();
 char file[MAX_PATH];sprintf_s(file,"%sCourseOverrides\\%08X.ai-native.bin",root,hash);
 FILE* f=nullptr;fopen_s(&f,file,"rb");if(!f){yellowNativeInitOK=GetFileAttributesA(file)==INVALID_FILE_ATTRIBUTES&&GetLastError()==ERROR_FILE_NOT_FOUND;return yellowNativeInitOK;}
 unsigned h[4]{};bool ok=fread(h,4,4,f)==4&&h[0]==0x494E3257&&h[1]==1&&h[2]==hash&&h[3]==yellowNavLegs.size();
 std::vector<std::vector<YellowNavPoint>> legs;
 if(ok)for(unsigned i=0;i<h[3];++i){unsigned n=0;if(fread(&n,4,1,f)!=1||n<1||n>256){ok=false;break;}
  std::vector<YellowNavPoint> points(n);if(fread(points.data(),sizeof(YellowNavPoint),n,f)!=n){ok=false;break;}
  for(auto& point:points)for(unsigned k=0;k<3;++k)if(!std::isfinite(point.p[k])||fabs(point.p[k])>100000||!std::isfinite(point.d[k])||fabs(point.d[k])>1.01f)ok=false;
  float gap=0;for(unsigned k=0;k<3;++k)gap+=fabs(points.back().p[k]-yellowNavLegs[i].back().p[k]);if(gap>.01f)ok=false;
  if(!ok)break;legs.push_back(std::move(points));
 }
 if(ok&&fgetc(f)!=EOF)ok=false;fclose(f);if(!ok){Log("GREEN_NATIVE_INIT_REFUSED event=%08X",hash);return false;}
 yellowNativeInitLegs=std::move(legs);yellowNativeInitOK=true;Log("GREEN_NATIVE_INIT_LOADED event=%08X driving_geometry_separate=1",hash);return true;
}
static int ComposeYellowNavigation(void* self,void* options,const std::vector<YellowNavPoint>& leg,RaceNavSeed* seed){
 auto original=*seed;WORD joined[510]{};unsigned count=0;bool ok=true;
 for(unsigned i=0;i<leg.size();++i){
  auto point=leg[i];int result=NativeRouteSearch(self,point.p,point.d,options);
  auto nav=static_cast<BYTE*>(self);auto n=*reinterpret_cast<unsigned*>(nav+0x2E0);auto path=*reinterpret_cast<WORD**>(nav+0x2E4);
  if(!result||!n||n>510||!path){ok=false;break;}
  // Native searches include more than one road at a waypoint boundary.
  // Remove the complete suffix/prefix overlap, or A,B + A,B,C becomes
  // A,B,A,B,C and native road following turns back at the seam.
  unsigned overlap=count<n?count:n;
  for(;overlap;--overlap){unsigned j=0;for(;j<overlap&&joined[count-overlap+j]==path[j];++j){}if(j==overlap)break;}
  for(unsigned j=overlap;j<n;++j){if(count&&joined[count-1]==path[j])continue;if(count==510){ok=false;break;}joined[count++]=path[j];}
  if(!ok)break;
  if(i+1<leg.size()){
   raceNavOriginal(self,point.p,point.d,original.lane,original.width);
   // Direction retries must start at this waypoint, never at the original CP.
   memcpy(seed->p,point.p,12);memcpy(seed->d,point.d,12);
  }
 }
 *seed=original;raceNavOriginal(self,original.p,original.d,original.lane,original.width);
 auto nav=static_cast<BYTE*>(self);auto path=*reinterpret_cast<WORD**>(nav+0x2E4);
 if(!ok||!path||!count){*reinterpret_cast<unsigned*>(nav+0x2E0)=0;Log("YELLOW_NAVIGATION_FAILED section=%d native_search=1",raceRouteSectionIndex);return 0;}
 memcpy(path,joined,count*sizeof(WORD));*reinterpret_cast<unsigned*>(nav+0x2E0)=count;
 Log("YELLOW_NAVIGATION_SECTION section=%d points=%u native_segments=%u original_CP_order=1",raceRouteSectionIndex,unsigned(leg.size()),count);return 1;
}
static int __fastcall RacePathTrace(void* self,void*,float* p,float* d,void* options){
 // The native solver also calls this for shortcut starts and ends, not just
 // the physical CP. Replaying a complete CP guide chain from each of those
 // intermediate origins creates loops and fails otherwise valid sections.
 // Keep its actual destination and native shortcut/filter semantics. Map
 // lines (including green bridges) are supplied only to direct driving.
 return NativeRouteSearch(self,p,d,options);
}
#include "YellowDriving.h"
static void ResetShortcutCursors();
static double __fastcall RaceSectionTrace(void* self,void*,float* p,float* d,int a,int b){
 if(a==0){ResetShortcutCursors();ResetYellowDriving();}
 raceRouteSectionIndex=a;raceNavSeedCount=0;memset(raceShortcutFilter,1,sizeof(raceShortcutFilter));
 const bool previous=raceRouteTracing;raceRouteTracing=true;double length=raceSectionOriginal(self,p,d,a,b);raceRouteTracing=previous;
 Log("RACE_ROUTE_SECTION begin=%d end=%d length=%.3f error=%u",a,b,length,*((BYTE*)self+0x4549));return length;
}
static void InstallRaceRouteTrace(){
#ifdef W2MW_NATIVE_AI_COMPARISON
 // A pass-through observer is a separate lab ASI. Do not install route
 // retries, expanded solver, door filtering or yellow hooks in this build.
 Log("NATIVE_AI_COMPARISON route_overrides=0 solver_replacement=0 door_filter=0 boost_module_required_absent=1");return;
#endif
 const BYTE cross[]={0x6A,0xFF,0x68,0x78,0x19,0x88,0x00};auto c=reinterpret_cast<void*>(0x76D7A0);
 if(!memcmp(c,cross,sizeof(cross))&&MH_CreateHook(c,RaceBarrierCross,reinterpret_cast<void**>(&raceBarrierCrossOriginal))==MH_OK&&MH_EnableHook(c)==MH_OK)Log("EDITOR_ROUTE_DOOR_FILTER_ACTIVE scoped=validated_editor_events");
 else Log("EDITOR_ROUTE_DOOR_FILTER_REFUSED ABI_or_hook");
 const BYTE nav[]={0x8B,0x54,0x24,0x10,0x53,0x8B,0x5C,0x24,0x08},section[]={0x6A,0xFF,0x68,0x1C,0x61,0x87,0x00};
 auto n=reinterpret_cast<void*>(0x7862D0),s=reinterpret_cast<void*>(0x5FE840);
 if(memcmp(n,nav,sizeof(nav))||memcmp(s,section,sizeof(section))){Log("RACE_ROUTE_TRACE_REFUSED guard");return;}
 auto expanded=MakeExpandedRouteSection();if(!expanded)return;
 if(MH_CreateHook(n,RaceNavTrace,reinterpret_cast<void**>(&raceNavOriginal))!=MH_OK)return;
 if(MH_CreateHook(s,RaceSectionTrace,reinterpret_cast<void**>(&raceSectionOriginal))!=MH_OK){MH_RemoveHook(n);return;}
 raceSectionOriginal=reinterpret_cast<decltype(raceSectionOriginal)>(expanded);
 if(MH_EnableHook(n)!=MH_OK||MH_EnableHook(s)!=MH_OK){MH_DisableHook(n);MH_DisableHook(s);MH_RemoveHook(n);MH_RemoveHook(s);return;}
 const BYTE path[]={0x8B,0x44,0x24,0x0C,0x8B,0x54,0x24,0x04};auto p=reinterpret_cast<void*>(0x788FA0);
 if(!memcmp(p,path,sizeof(path))&&MH_CreateHook(p,RacePathTrace,reinterpret_cast<void**>(&racePathOriginal))==MH_OK)MH_EnableHook(p);
 InstallYellowDriving();
 Log("RACE_ROUTE_TRACE_ACTIVE filter_capacity=256 native_section_algorithm=1");
}
