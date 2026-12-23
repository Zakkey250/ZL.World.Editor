#pragma once

static bool UsesNativeRockport(){
 return !HasWorldPath("W2CMWPublic\\installation.json") &&
        !HasWorldPath("W2CMWPublic\\transaction.json") &&
        !HasWorldPath("W2CMWPublic\\generations",true);
}

static bool CompetingWorldLoader(){
 for(const char* name:{"W2CMWPublic.asi","W2CMWv2.asi","World2MWNativeLoader.asi","NFSMWMapLoader.asi"}){
  if(GetModuleHandleA(name))return true;
  for(const char* folder:{"","scripts\\","update\\","update\\scripts\\"})
   if(HasWorldPath((std::string(folder)+name).c_str()))return true;
 }
 return false;
}

static void ConfigureReplacementTestLaunch(){
 const auto settings=Path("ZL.World.Loader/runtime.ini");
 if(!GetPrivateProfileIntA("Replacement","TestLaunch",0,settings.c_str())&&
    !GetEnvironmentVariableA("ZL_REPLACEMENT_TEST_LAUNCH",nullptr,0))return;
 const BYTE expected[]={0xA1,0x64,0x60,0x92,0x00,0x85,0xC0};
 if(memcmp(reinterpret_cast<void*>(0x6EA040),expected,sizeof(expected))){
  Log("ZL_REPLACEMENT_TEST_REFUSED SkipFE signature");return;
 }
 // The native test mode enters a free drive with the stock test car and no career save.
 *reinterpret_cast<unsigned*>(0x926064)=1;
 *reinterpret_cast<unsigned*>(0x926090)=50;
 *reinterpret_cast<unsigned*>(0x926094)=0;
 Log("ZL_REPLACEMENT_TEST_ACTIVE SkipFE=1 traffic=50");
}

static void InitializeRockport(){
 if(!HasWorldPath("TRACKS\\L2RA.BUN")||!HasWorldPath("TRACKS\\STREAML2RA.BUN")){
  Log("ZL_WORLD_REFUSED Rockport tracks are missing");return;
 }
 if(!HasWorldPath("ZL.StockRockport\\mount.json")){
  if(HasWorldPath("ZL.World.Loader\\Assembly\\mount.json"))
   Log("ZL_ASSEMBLY_REFUSED a W2C base is required");
  Log("ZL_WORLD_MODE_ACTIVE mode=stock native_streaming=1 overlay=none");return;
 }
 if(!OpenStockCity()||!InstallLargeAddressPoolRanges())return;
 auto mh=MH_Initialize();
 if(mh!=MH_OK&&mh!=MH_ERROR_ALREADY_INITIALIZED){Log("STOCK_SCENERY_REFUSED MinHook");return;}
 if(stockReplacement&&!InstallReplacementMaps()){Log("STOCK_REPLACEMENT_MAPS_REFUSED");return;}
 auto draw=reinterpret_cast<void*>(0x723FA0);
 const BYTE expected[]={0x83,0xec,0x14,0x53,0x8b,0x5c,0x24,0x20,0x56};
 if(memcmp(draw,expected,sizeof(expected))||MH_CreateHook(draw,DrawHook,reinterpret_cast<void**>(&nativeOriginalDraw))!=MH_OK){
  Log("STOCK_SCENERY_REFUSED");return;
 }
 if(MH_EnableHook(draw)!=MH_OK){MH_RemoveHook(draw);Log("STOCK_DRAW_REFUSED");return;}
 // A replacement owns the ground and wall queries. The additive bridge
 // would also publish the hidden Rockport floors into the solver's cache.
 if(!StartStreaming()||!(stockReplacement?InstallNativeCollision():InstallStockEditorCollision())){
  MH_DisableHook(draw);MH_RemoveHook(draw);Log("STOCK_OVERLAY_REFUSED worker or contact hooks");return;
 }
 eventBarrierCollision=CityWalls;
 InitNativeProps();
 loaderActive=true;W2V2Status.flags|=4;
 if(stockReplacement){
  const auto settings=Path("ZL.World.Loader/runtime.ini");
  stockReplacementFastStart=GetPrivateProfileIntA("Replacement","FastStart",1,settings.c_str())!=0;
  if(stockReplacementFastStart&&stockReplacementSpawn){
   const auto& start=*stockReplacementSpawn;
   cameraPosition={start.z,-start.x,start.y};
   Select();
  }
  InitStockSafehouses();
  InstallStockReplacementResume();
  ConfigureReplacementTestLaunch();
  Log("ZL_WORLD_MODE_ACTIVE mode=replacement native_streaming=1 original_scenery=0 original_contacts=0");
 }
 else{
  Log("ZL_STOCK_ROCKPORT_ACTIVE original_scenery=1 original_contacts=1");
  Log("ZL_WORLD_MODE_ACTIVE mode=stock native_streaming=1 overlay=Rockport");
 }
}
