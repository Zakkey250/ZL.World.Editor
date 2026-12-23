#pragma once
// Explicit TestWaitForFullField in marked local lab only: let trailing racers cross the physical goal
// before the player's normal post-race frontend transition ends their race.
static void (__cdecl* neoOriginalRaceFinish)(void*)=nullptr;
static void (__thiscall* neoOriginalRaceEnd)(void*)=nullptr;
static bool neoDeferredRaceEnd=false;
static void (__cdecl* neoOriginalRaceResults)()=nullptr;
static bool neoDeferredRaceResults=false;
static void (__cdecl* neoOriginalRaceStop)()=nullptr;
static void (__cdecl* neoOriginalResultsShow)(bool)=nullptr;
static bool neoDeferredRaceStop=false,neoDeferredResultsShow=false,neoDeferredShowArgument=false;
static void* neoDeferredFinishActor=nullptr;
static BYTE* neoDeferredFinishRace=nullptr;
static unsigned neoDeferredFinishSlot=~0u;
static bool NeoLocalFieldPending(BYTE* race){
 if(!race||*reinterpret_cast<unsigned*>(race+0x1958)!=4)return false;
 for(unsigned i=0;i<4;++i){auto info=race+0x18+i*0x194;
  if(!info[0x21]||*reinterpret_cast<int*>(info+0x28)<1||info[0x190])return true;
 }
 return false;
}
static bool NeoLocalOpponentFinished(BYTE* race,unsigned playerSlot){
 for(unsigned i=0;i<4;++i){if(i==playerSlot)continue;auto info=race+0x18+i*0x194;
  if(info[0x21]&&*reinterpret_cast<int*>(info+0x28)>=1&&!info[0x190])return true;
 }
 return false;
}
static bool NeoLocalTransitionPending(){
 auto race=*reinterpret_cast<BYTE**>(0x91E000);
 return neoSettings.testMode&&neoSettings.autoStart&&neoSettings.waitForFullField&&neoDeferredFinishActor&&race==neoDeferredFinishRace&&NeoLocalFieldPending(race);
}
static void __cdecl NeoLocalRaceStop(){
 if(NeoLocalTransitionPending()){
  if(!neoDeferredRaceStop)Log("MW_NEOAI_LOCAL_FIELD_GATE defer_simulation_stop=1 caller=%08X trailing_actual_goals_pending=1",unsigned(reinterpret_cast<uintptr_t>(_ReturnAddress())));
  neoDeferredRaceStop=true;return;
 }neoOriginalRaceStop();
}
static void __cdecl NeoLocalResultsShow(bool argument){
 if(NeoLocalTransitionPending()){
  if(!neoDeferredResultsShow)Log("MW_NEOAI_LOCAL_FIELD_GATE defer_results_frontend=1 caller=%08X trailing_actual_goals_pending=1",unsigned(reinterpret_cast<uintptr_t>(_ReturnAddress())));
  neoDeferredResultsShow=true;neoDeferredShowArgument=argument;return;
 }neoOriginalResultsShow(argument);
}
static void __fastcall NeoLocalRaceEnd(void* self,void*){
 // GRaceStatus::EndRace also estimates unfinished racers' results through
 // 006007B0, independently of the player's post-race frontend callback.
 // Defer that entire operation, not individual timer/finished flag writes.
 if(neoSettings.testMode&&neoSettings.autoStart&&neoSettings.waitForFullField&&neoDeferredFinishActor&&
    self==neoDeferredFinishRace&&self==*reinterpret_cast<void**>(0x91E000)&&
    NeoLocalFieldPending(static_cast<BYTE*>(self))){
  if(!neoDeferredRaceEnd)Log("MW_NEOAI_LOCAL_FIELD_GATE defer_race_end=1 trailing_actual_goals_pending=1");
  neoDeferredRaceEnd=true;return;
 }
 neoOriginalRaceEnd(self);
}
static void __cdecl NeoLocalRaceResults(){
 auto race=*reinterpret_cast<BYTE**>(0x91E000);
 // The result transition calls EndRace, then independently stops racing
 // and opens the results frontend. Suppressing only EndRace leaves the last
 // actor frozen without a goal. Hold this whole no-argument transition too.
 if(neoSettings.testMode&&neoSettings.autoStart&&neoSettings.waitForFullField&&neoDeferredFinishActor&&
    race==neoDeferredFinishRace&&NeoLocalFieldPending(race)){
  if(!neoDeferredRaceResults)Log("MW_NEOAI_LOCAL_FIELD_GATE defer_result_transition=1 trailing_actual_goals_pending=1");
  neoDeferredRaceResults=true;return;
 }
 neoOriginalRaceResults();
}
static void __cdecl NeoLocalRaceFinish(void* actor){
 auto race=*reinterpret_cast<BYTE**>(0x91E000);
 if(neoSettings.testMode&&neoSettings.autoStart&&neoSettings.waitForFullField&&actor&&race&&*reinterpret_cast<unsigned*>(race+0x1958)==4){
  int index=reinterpret_cast<int(__cdecl*)(void*)>(0x60DAE0)(actor)-1;
  if(index>=0&&index<4){auto info=race+0x18+index*0x194;
   // Native 0x6119F0 identifies the player through ISimable::IsPlayer
   // (vtable slot 9). GRacerInfo +0x10 is ranking, not player identity.
   auto isPlayer=reinterpret_cast<bool(__thiscall*)(void*)>((*reinterpret_cast<void***>(actor))[9]);
   if(isPlayer(actor)&&*reinterpret_cast<int*>(info+0x28)>=1&&!info[0x190]&&NeoLocalOpponentFinished(race,unsigned(index))&&NeoLocalFieldPending(race)){
    // Use the exact native timer stop at the actual goal callback. Never
    // synthesize laps, completion, elapsed time, speed or position.
    reinterpret_cast<void(__thiscall*)(void*)>(0x5E97B0)(info);
    neoDeferredFinishActor=actor;neoDeferredFinishRace=race;neoDeferredFinishSlot=unsigned(index);
    Log("MW_NEOAI_LOCAL_FIELD_GATE defer_player_frontend=1 slot=%u native_goal_lap=%d native_timer_stopped=1",unsigned(index),*reinterpret_cast<int*>(info+0x28));return;
   }
  }
 }
 neoOriginalRaceFinish(actor);
}
static void TickNeoLocalCompletion(){
 if(!neoDeferredFinishActor)return;
 auto race=*reinterpret_cast<BYTE**>(0x91E000);
 if(!neoSettings.testMode||!neoSettings.autoStart||!neoSettings.waitForFullField||race!=neoDeferredFinishRace){neoDeferredFinishActor=nullptr;neoDeferredFinishRace=nullptr;neoDeferredRaceEnd=neoDeferredRaceResults=neoDeferredRaceStop=neoDeferredResultsShow=false;return;}
 if(NeoLocalFieldPending(race))return;
 void* actor=neoDeferredFinishActor;
 if(reinterpret_cast<int(__cdecl*)(void*)>(0x60DAE0)(actor)-1!=int(neoDeferredFinishSlot))return;
 bool endRequested=neoDeferredRaceEnd,resultsRequested=neoDeferredRaceResults,stopRequested=neoDeferredRaceStop,showRequested=neoDeferredResultsShow,showArgument=neoDeferredShowArgument;
 neoDeferredFinishActor=nullptr;neoDeferredFinishRace=nullptr;neoDeferredRaceEnd=neoDeferredRaceResults=neoDeferredRaceStop=neoDeferredResultsShow=false;
 Log("MW_NEOAI_LOCAL_FIELD_GATE release_player_frontend=1 all_four_native_goals=1 native_times_preserved=1");neoOriginalRaceFinish(actor);
 if(race==*reinterpret_cast<BYTE**>(0x91E000)){
  if(resultsRequested)neoOriginalRaceResults();
  else {
   if(endRequested)neoOriginalRaceEnd(race);
   if(stopRequested)neoOriginalRaceStop();
   if(showRequested)neoOriginalResultsShow(showArgument);
  }
 }
}
static bool InstallNeoLocalCompletion(){
 if(!neoSettings.testMode||!neoSettings.autoStart||!neoSettings.waitForFullField)return true;
 const BYTE guard[]={0x64,0xA1,0,0,0,0,0x6A,0xFF,0x68,0xFE,0x66,0x87,0};
 const BYTE indexGuard[]={0x8B,0x0D,0,0xE0,0x91,0,0x56,0x57,0x33,0xF6};
 const BYTE timerGuard[]={0x83,0xEC,0x10,0x56,0x8B,0xF1,0x8A,0x86,0x54,0x01,0,0};
 const BYTE endGuard[]={0xA1,0,0xE0,0x91,0,0x53,0x8B,0xD9,0x83,0xB8,0x64,0x19,0,0,1};
 const BYTE stopGuard[]={0x8B,0x0D,0,0xE0,0x91,0,0xE8,0xE5,0xAC,0xFD,0xFF};
 const BYTE showGuard[]={0x64,0xA1,0,0,0,0,0x8B,0x0D,0,0xE0,0x91,0,0x6A,0xFF};
 const BYTE resultsGuard[]={0x8B,0x0D,0,0xE0,0x91,0,0x83,0xEC,0x14,0x56,0x57,0xE8,0x80,0x02,0xFF,0xFF};
 auto target=reinterpret_cast<void*>(0x6119F0);
 auto endTarget=reinterpret_cast<void*>(0x6021B0);
 auto resultsTarget=reinterpret_cast<void*>(0x611F20);
 auto stopTarget=reinterpret_cast<void*>(0x60DEB0),showTarget=reinterpret_cast<void*>(0x60AC20);
 if(memcmp(target,guard,sizeof(guard))||memcmp(reinterpret_cast<void*>(0x60DAE0),indexGuard,sizeof(indexGuard))||memcmp(reinterpret_cast<void*>(0x5E97B0),timerGuard,sizeof(timerGuard))||memcmp(endTarget,endGuard,sizeof(endGuard))||memcmp(resultsTarget,resultsGuard,sizeof(resultsGuard))||memcmp(stopTarget,stopGuard,sizeof(stopGuard))||memcmp(showTarget,showGuard,sizeof(showGuard))){Log("MW_NEOAI_LOCAL_FIELD_GATE_REFUSED native_guards=0");return false;}
 struct Hook {void* target;void* detour;void** original;};
 Hook hooks[]={{target,reinterpret_cast<void*>(NeoLocalRaceFinish),reinterpret_cast<void**>(&neoOriginalRaceFinish)},
  {endTarget,reinterpret_cast<void*>(NeoLocalRaceEnd),reinterpret_cast<void**>(&neoOriginalRaceEnd)},
  {resultsTarget,reinterpret_cast<void*>(NeoLocalRaceResults),reinterpret_cast<void**>(&neoOriginalRaceResults)},
  {stopTarget,reinterpret_cast<void*>(NeoLocalRaceStop),reinterpret_cast<void**>(&neoOriginalRaceStop)},
  {showTarget,reinterpret_cast<void*>(NeoLocalResultsShow),reinterpret_cast<void**>(&neoOriginalResultsShow)}};
 unsigned created=0;bool ok=true;
 for(auto& hook:hooks){if(MH_CreateHook(hook.target,hook.detour,hook.original)!=MH_OK){ok=false;break;}++created;}
 if(ok)for(auto& hook:hooks)if(MH_EnableHook(hook.target)!=MH_OK){ok=false;break;}
 if(!ok){for(unsigned i=0;i<created;++i){MH_DisableHook(hooks[i].target);MH_RemoveHook(hooks[i].target);}return false;}
 Log("MW_NEOAI_LOCAL_FIELD_GATE installed=1 native_end_race_guarded=1 native_results_guarded=1 simulation_stop_guarded=1 result_frontend_guarded=1 marked_local_test_only=1");return true;
}
