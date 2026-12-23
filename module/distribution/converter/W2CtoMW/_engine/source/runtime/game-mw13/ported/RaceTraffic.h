#pragma once
#include "../NeoAI/TrafficPolicy.h"
static float (__cdecl* originalRaceTrafficDensity)()=nullptr;
static unsigned raceTrafficPercent=30;
static float __cdecl EditorRaceTrafficDensity(){
 const float nativeDensity=originalRaceTrafficDensity();
 auto race=*reinterpret_cast<BYTE**>(0x91E000);
 // The native getter uses the same GRaceStatus::PlayMode test. Keep the
 // reduction for trailing racers after the leader finishes, until free roam.
 const bool racing=race&&*reinterpret_cast<unsigned*>(race+0x1960)==1;
 const float effective=mwneo::RaceTrafficDensity(nativeDensity,racing,raceTrafficPercent);
 static DWORD reported=0;static int previous=-1;DWORD now=GetTickCount();
 if(previous!=int(racing)||now-reported>=5000){
  previous=int(racing);reported=now;
  Log("MW_RACE_TRAFFIC race=%u percent=%u native_density=%.6f effective_density=%.6f",unsigned(racing),racing?raceTrafficPercent:100,nativeDensity,effective);
 }
 return effective;
}
static bool InstallEditorRaceTraffic(){
 // English 1.3 traffic manager density getter. Its only native caller is
 // the traffic update at 439BBD, feeding spawn accumulators and traffic AI.
 const BYTE guard[]={0xA1,0xC8,0x85,0x98,0x00,0x85,0xC0,0x75,0x13};
 const BYTE caller[]={0xE8,0x5E,0x50,0xFE,0xFF,0xD9,0x54,0x24,0x0C};
 auto target=reinterpret_cast<void*>(0x41EC20);
 if(memcmp(target,guard,sizeof(guard))||memcmp(reinterpret_cast<void*>(0x439BBD),caller,sizeof(caller))){Log("MW_RACE_TRAFFIC_REFUSED native_guard=0");return false;}
 raceTrafficPercent=unsigned(std::clamp(int(GetPrivateProfileIntA("MWEventEditor","RaceTrafficPercent",30,Path("W2CMWv2.ini").c_str())),0,100));
 if(MH_CreateHook(target,EditorRaceTrafficDensity,reinterpret_cast<void**>(&originalRaceTrafficDensity))!=MH_OK){Log("MW_RACE_TRAFFIC_REFUSED create_hook=0");return false;}
 if(MH_EnableHook(target)!=MH_OK){MH_RemoveHook(target);Log("MW_RACE_TRAFFIC_REFUSED enable_hook=0");return false;}
 Log("MW_RACE_TRAFFIC installed=1 percent=%u query_scale_only=1 native_free_roam_preserved=1",raceTrafficPercent);return true;
}
