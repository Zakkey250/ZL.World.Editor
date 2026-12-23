#pragma once
#include "../NeoAI/Types.h"
struct NeoSettings {
 unsigned controller=2;bool enabled=true,testMode=false,autoStart=false,waitForFullField=false,telemetry=true;mwneo::Profile profile{};
};
static NeoSettings neoSettings;
static void LoadNeoSettings(){
 const auto file=Path("W2CMWv2.ini");char mode[32]{};
 GetPrivateProfileStringA("W2CRaceAI","Controller","NeoAI",mode,sizeof(mode),file.c_str());
 neoSettings.controller=_stricmp(mode,"Native")==0?0u:(_stricmp(mode,"CustomAI")==0?1u:2u);
 neoSettings.enabled=GetPrivateProfileIntA("W2CRaceAI","Enabled",1,file.c_str())!=0;
 neoSettings.telemetry=GetPrivateProfileIntA("W2CRaceAI","DebugTelemetry",1,file.c_str())!=0;
 neoSettings.profile.maxSpeed=std::clamp(float(GetPrivateProfileIntA("W2CRaceAI","MaxTargetSpeedKmh",330,file.c_str())),80.f,400.f)/3.6f;
 // Use the same envelope as the four-car lab validation when no receiving
 // PC override exists. Explicit per-PC settings retain precedence.
 neoSettings.profile.lateralAccel=std::clamp(float(GetPrivateProfileIntA("W2CRaceAI","MaxLateralAcceleration",66,file.c_str())),12.f,70.f);
 neoSettings.testMode=GetPrivateProfileIntA("W2CRaceAI","TestMode",0,file.c_str())!=0;
 neoSettings.autoStart=GetPrivateProfileIntA("W2CRaceAI","AutoStartEvent",0,file.c_str())!=0;
 neoSettings.waitForFullField=GetPrivateProfileIntA("W2CRaceAI","TestWaitForFullField",0,file.c_str())!=0;
 if(editorStock){neoSettings.enabled=false;neoSettings.testMode=neoSettings.autoStart=false;}
#ifdef W2MW_NATIVE_AI_COMPARISON
 // The comparison binary retains world rendering/collision only. No driver,
 // editor route composition, boost bridge or NeoAI test setup is eligible.
 neoSettings.controller=0;neoSettings.enabled=false;
 neoSettings.testMode=neoSettings.autoStart=false;
#endif
 if(neoSettings.testMode||neoSettings.autoStart){
  // Explicit local-only marker written by the bounded test harness. Never
  // shipped. Production launch cannot silently enable the lab start path.
  FILE* f=nullptr;fopen_s(&f,Path("MWNeoAI.local-test").c_str(),"rb");char marker[48]{};constexpr char expected[]="MW_NEOAI_LOCAL_SANDBOX_TEST_ONLY_V1\n";
  bool local=f&&fread(marker,1,sizeof(expected)-1,f)==sizeof(expected)-1&&!memcmp(marker,expected,sizeof(expected)-1);if(f)fclose(f);
  const BYTE guard[]={0xA1,0x64,0x60,0x92,0x00,0x85,0xC0};
  if(!local||memcmp(reinterpret_cast<void*>(0x6EA040),guard,sizeof(guard))){neoSettings.testMode=neoSettings.autoStart=false;Log("MW_NEOAI_TEST_REFUSED local_marker_or_SkipFE_guard=0");}
  else if(neoSettings.testMode&&neoSettings.autoStart){
   static const char event[]="1.2.1";
   // Native SkipFE event name buffer: referenced by 006EA075, Jenkins hash
   // 004519D0 -> event lookup 005FB710, then normal race parameter/start calls.
   auto hash=reinterpret_cast<unsigned(__cdecl*)(const char*)>(0x4519D0)(event);
   const BYTE eventGuard[]={0x68,0x68,0x60,0x92,0x00};DWORD old=0;
   // The original name buffer has only 24 bytes before another setting.
   // Redirect this guarded push to our persistent string; never overflow it.
   if(hash==0x3CF6A694&&!memcmp(reinterpret_cast<void*>(0x6EA075),eventGuard,sizeof(eventGuard))&&VirtualProtect(reinterpret_cast<void*>(0x6EA075),5,PAGE_EXECUTE_READWRITE,&old)){
    *reinterpret_cast<const char**>(0x6EA076)=event;DWORD ignored;VirtualProtect(reinterpret_cast<void*>(0x6EA075),5,old,&ignored);FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(0x6EA075),5);
    *reinterpret_cast<char*>(0x926068)='1';*reinterpret_cast<unsigned*>(0x926064)=1;
   // Match the user's blue/silver career GTR. This is also the verified
   // English executable's original SkipFE car string, not the road variant.
   static const char car[]="bmwm3gtre46";*reinterpret_cast<const char**>(0x8F86A8)=car;
   Log("MW_NEOAI_TEST_CAR collection=%s reference=career_GTR local_only=1",car);
    *reinterpret_cast<unsigned*>(0x926080)=3; // SkipFE -> GRaceParameters +18 opponent count.
    // SkipFE otherwise overrides the event's TrafficLevel with zero. The
    // harness copies the selected event's native level, not an arbitrary
    // benchmark density. RaceTraffic scales the resulting query to 30%.
    const unsigned traffic=std::clamp(unsigned(GetPrivateProfileIntA("W2CRaceAI","TestTrafficLevel",50,file.c_str())),0u,100u);
    *reinterpret_cast<unsigned*>(0x926090)=traffic;
    *reinterpret_cast<unsigned*>(0x926094)=0;
    Log("MW_NEOAI_TEST_TRAFFIC native_event_level=%u SkipFE_traffic_enabled=1",traffic);
    // The no-save SkipFE player defaults to unmodified performance. Use
    // native MatchPerformance during construction to match the upgraded
    // BMW reference; this patch is behind the local-only marker and guards.
    const BYTE performanceGuard[]={0x8B,0x15,0x78,0x60,0x92,0x00};
    const unsigned performance=std::clamp(unsigned(GetPrivateProfileIntA("W2CRaceAI","TestPerformancePercent",100,file.c_str())),0u,100u);
    if(!memcmp(reinterpret_cast<void*>(0x6F48A8),performanceGuard,sizeof(performanceGuard))&&VirtualProtect(reinterpret_cast<void*>(0x6F48A8),6,PAGE_EXECUTE_READWRITE,&old)){
     BYTE patch[6]={0xBA,0,0,0,0,0x90};const float percent=performance*.01f;memcpy(patch+1,&percent,4);
     memcpy(reinterpret_cast<void*>(0x6F48A8),patch,6);DWORD ignored;VirtualProtect(reinterpret_cast<void*>(0x6F48A8),6,old,&ignored);FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(0x6F48A8),6);
     Log("MW_NEOAI_TEST_PERFORMANCE native_MatchPerformance=1 percent=%u local_only=1 save_load=skipped",performance);
    }else{neoSettings.testMode=neoSettings.autoStart=false;Log("MW_NEOAI_TEST_REFUSED performance_spawn_guard=0");}
    Log("MW_NEOAI_TEST_ARMED event=1.2.1 event_id_hash=%08X collection=66E23784 local_only=1 native_event_start=1 event_buffer_preserved=1",hash);
   }else{neoSettings.testMode=neoSettings.autoStart=false;Log("MW_NEOAI_TEST_REFUSED event_hash=%08X",hash);}
  }
 }
 Log("MW_NEOAI_CONFIG controller=%s enabled=%u TestMode=%u AutoStartEvent=%u max_kmh=%.0f lateral_accel=%.1f",neoSettings.controller==2?"NeoAI":(neoSettings.controller==1?"CustomAI":"Native"),unsigned(neoSettings.enabled),unsigned(neoSettings.testMode),unsigned(neoSettings.autoStart),neoSettings.profile.maxSpeed*3.6f,neoSettings.profile.lateralAccel);
}
#pragma comment(linker,"/EXPORT:W2MW_RaceControllerV1=_W2MW_RaceControllerV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_RaceControllerV1(){return editorStock?1u:(neoSettings.enabled?neoSettings.controller:0u);}
#pragma comment(linker,"/EXPORT:W2MW_LocalRaceTestV1=_W2MW_LocalRaceTestV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_LocalRaceTestV1(){return neoSettings.testMode&&neoSettings.autoStart;}
#pragma comment(linker,"/EXPORT:W2MW_NeoProfileV1=_W2MW_NeoProfileV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_NeoProfileV1(mwneo::Profile* out,unsigned size){if(!out||size!=sizeof(*out))return 0;*out=neoSettings.profile;return 1;}
static void TickNeoLocalTest(){
 if(!neoSettings.testMode||!neoSettings.autoStart)return;
 static ULONGLONG last=0;auto now=GetTickCount64();if(now-last<1000)return;last=now;
 auto race=*reinterpret_cast<BYTE**>(0x91E000);if(!race)return;
 // SunSet initializes SkipFE traffic as float bits although the native
 // getter reads an integer percentage. Restore only this lab's event level
 // after startup; ordinary launches never enter this marked test function.
 *reinterpret_cast<unsigned*>(0x926090)=std::clamp(unsigned(GetPrivateProfileIntA("W2CRaceAI","TestTrafficLevel",50,Path("W2CMWv2.ini").c_str())),0u,100u);
 *reinterpret_cast<unsigned*>(0x926094)=0;
 // Read native completion separately from controller ownership. The native
 // finish transition can release driving callbacks before another sample.
 unsigned racers=*reinterpret_cast<unsigned*>(race+0x1958);
 static void* observedRace=nullptr;static unsigned finishedMask=0;
 if(observedRace!=race){observedRace=race;finishedMask=0;}
 if(racers<=16)for(unsigned i=0;i<racers;++i){auto info=race+0x18+i*0x194;
  if(info[0x21]&&!(finishedMask&(1u<<i))){finishedMask|=1u<<i;
   // GRacerInfo::mRaceTimer at +14C (12-byte GTimer); its stopped total is
   // the native race result, excluding launcher/loading/countdown time.
   float raceSeconds=*reinterpret_cast<float*>(info+0x150);
   bool timerRunning=info[0x154]!=0;
   bool dnf=info[0x190]!=0;int laps=*reinterpret_cast<int*>(info+0x28);
   SYSTEMTIME observed{};GetLocalTime(&observed);
   Log("MW_NEOAI_LOCAL_FINISH handle=%u slot=%u CP=%d lap=%d native_finished=1 race_seconds=%.3f timer_running=%u native_timer_valid=%u native_goal_crossed=%u dnf=%u traffic_hits=%u native_rank=%u observed_wall=%04u-%02u-%02uT%02u:%02u:%02u.%03u",*reinterpret_cast<unsigned*>(info),i,*reinterpret_cast<int*>(info+0x2C),laps,raceSeconds,unsigned(timerRunning),unsigned(!timerRunning&&std::isfinite(raceSeconds)&&raceSeconds>0&&raceSeconds<3600),unsigned(laps>=1&&!dnf),unsigned(dnf),*reinterpret_cast<unsigned*>(info+0x118),*reinterpret_cast<unsigned*>(info+0x10),unsigned(observed.wYear),unsigned(observed.wMonth),unsigned(observed.wDay),unsigned(observed.wHour),unsigned(observed.wMinute),unsigned(observed.wSecond),unsigned(observed.wMilliseconds));
  }
 }
 static bool started=false;static unsigned attempts=0;
 if(*reinterpret_cast<unsigned*>(race+0x1958))started=true;
 if(!started&&attempts<5&&*reinterpret_cast<unsigned*>(0x925E90)==6){
  ++attempts;auto manager=*reinterpret_cast<void**>(0x91E004);
  auto event=reinterpret_cast<void*(__thiscall*)(void*,unsigned)>(0x5FB710)(manager,0x3CF6A694);
  reinterpret_cast<void(__cdecl*)()>(0x6EA040)();Log("MW_NEOAI_LOCAL_START attempt=%u racers=%u event_record=%p",attempts,*reinterpret_cast<unsigned*>(race+0x1958),event);return;
 }
 if(*reinterpret_cast<unsigned*>(race+0x1960)!=1||!race[0x198A]||!race[0x1978])return;
 if(EditorRouteCourseHash()!=0x66E23784)return;
 const BYTE guard[]={0x8B,0x44,0x24,0x04,0x85,0xC0,0x75,0x12};
 if(memcmp(reinterpret_cast<void*>(0x6123B0),guard,sizeof(guard)))return;
 reinterpret_cast<void(__cdecl*)(bool)>(0x6123B0)(true);
 Log("MW_NEOAI_LOCAL_AUTOPILOT event=66E23784 car=bmwm3gtre46 save_load=skipped");
}
