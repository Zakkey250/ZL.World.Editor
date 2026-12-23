#pragma once
// GCharacter's verified racer spawn path owns ESI as its chosen vehicle key.
// Replace before both pvehicle construction and Sim::Param::Spawn's model key
// are populated, so model, ride parts, physics and native sound agree.
static unsigned __cdecl ChooseEditorOpponent(unsigned original){
 unsigned event=EditorRouteCourseHash();if(!event)return original;
 char config[MAX_PATH];sprintf_s(config,"%sCourseOverrides\\%08X.opponents.ini",root,event);
 if(!GetPrivateProfileIntA("Opponents","NativeFreeRoamSelection",0,config))return original;
 auto module=GetModuleHandleA("NFSMWNativeFreeRoamRacers.asi");if(!module)return original;
 auto choose=reinterpret_cast<unsigned(__cdecl*)()>(GetProcAddress(module,"NFR_SelectEventOpponentV1"));if(!choose)return original;
 unsigned selected=choose();Log("EDITOR_OPPONENT_SELECTION original=%08X selected=%08X native_spawn=1",original,selected);
 return selected?selected:original;
}
static __declspec(naked) void EditorOpponentKeyBridge(){
 __asm {
  pushfd
  pushad
  push esi
  call ChooseEditorOpponent
  add esp,4
  mov [esp+4],eax // pushad saved ESI
  popad
  popfd
  push 0
  push 0
  push esi
  push 05E8F63h
  ret
 }
}
static void InstallEditorOpponentSelection(){
 auto site=reinterpret_cast<BYTE*>(0x5E8F5E);
 const BYTE guard[]={0x6A,0x00,0x6A,0x00,0x56,0x8D,0x4C,0x24,0x64,0xE8,0x34,0xBF,0xEF,0xFF};
 const BYTE racer[]={0xC7,0x44,0x24,0x48,0x03,0x00,0x00,0x00};
 if(memcmp(site,guard,sizeof(guard))||memcmp(reinterpret_cast<void*>(0x5E9069),racer,sizeof(racer))){Log("EDITOR_OPPONENT_REFUSED native_spawn_guard");return;}
 DWORD old=0;if(!VirtualProtect(site,5,PAGE_EXECUTE_READWRITE,&old))return;
 site[0]=0xE9;*reinterpret_cast<unsigned*>(site+1)=unsigned(EditorOpponentKeyBridge)-unsigned(site+5);
 DWORD ignored;VirtualProtect(site,5,old,&ignored);FlushInstructionCache(GetCurrentProcess(),site,5);
 Log("EDITOR_OPPONENT_ACTIVE provider=NFR_SelectEventOpponentV1 scoped=editor_events native_spawn=1");
}
