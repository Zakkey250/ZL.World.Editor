#pragma once
#include <NFSPluginSDK/Game.MW05/Types/IPlayer.h>
#include <NFSPluginSDK/Game.MW05/Types/ISimable.h>
#include <NFSPluginSDK/Game.MW05/Types/IRigidBody.h>
#include <NFSPluginSDK/Game.MW05/Types/IVehicle.h>

// Seacrest County has no connecting roads to Rockport, so the only way to reach
// an added district is a warp. Del cycles through every placement that carries a
// safehouse, in package (registration) order, and wraps at the end.
struct StockSite { float x = 0.f, y = 0.f, z = 0.f, fx = 0.f, fz = 1.f; };
static std::vector<StockSite> stockSites;
static std::optional<StockSite> stockReplacementSpawn;
static std::optional<StockSite> stockReplacementStart;
static std::optional<StockSite> stockReplacementSafehouseExit;
static bool stockReplacementResumePending=false;
static DWORD stockReplacementResumeStarted=0;
static bool stockWarpHeld = false;
static unsigned stockWarpIndex = 0;
static NFSPluginSDK::MW05::UMath::Vector3 stockWarpTarget{};
static bool stockWarpActive = false;
static int stockWarpTriesLeft = 0;
static NFSPluginSDK::MW05::UMath::Vector3 stockWarpSiteForward{0.f, 0.f, 1.f};
static DWORD stockWarpUntil = 0;

static NFSPluginSDK::MW05::IRigidBody* StockWarpBody(){
 // Only the player list path is verified for writes. The vehicle entity table
 // (0x92CD1C) gives a valid position pointer for reads but is not an IRigidBody,
 // and writing through it crashed the game on the first warp test.
 auto players = *reinterpret_cast<NFSPluginSDK::MW05::IPlayer***>(0x92D87C);
 unsigned count = *reinterpret_cast<unsigned*>(0x92D884);
 if(!players || count > 8)return nullptr;
 for(unsigned i = 0; i < count; ++i){
  if(!players[i] || !players[i]->IsLocal())continue;
  auto sim = players[i]->GetSimable();
  return sim ? sim->GetRigidBody() : nullptr;
 }
 return nullptr;
}

static bool StockReplacementHasGround(const Vec3& point,RayHit& hit){
 return collision.Ray({point.x,point.y+2.f,point.z},{point.x,point.y-8.f,point.z},hit,true);
}

static void PrepareStockReplacementResume(){
 if(!stockReplacementResumePending||stockReplacementSpawn||!stockReplacementStart)return;
 if(GetTickCount()-stockReplacementResumeStarted>=8000){
  stockReplacementResumePending=false;
  return;
 }
 auto race=NFSPluginSDK::MW05::GRaceStatus::Get();
 if(!race)return;
 if(race->mPlayMode!=NFSPluginSDK::MW05::GRaceStatus::PlayMode::Roaming){
  stockReplacementResumePending=false;
  return;
 }
 const auto body=StockWarpBody();
 if(!body)return;
 const auto position=body->GetPosition();
 stockReplacementResumePending=false;
 RayHit ground;
 if(StockReplacementHasGround({position.y,position.z,position.x},ground))return;
 stockReplacementSpawn=stockReplacementSafehouseExit?stockReplacementSafehouseExit:stockReplacementStart;
 stockReplacementBeforeSpawn=true;
 stockReplacementFirstDrive=0;
 Log("ZL_REPLACEMENT_RESUME_RELOCATE native=%.3f,%.3f,%.3f",position.x,position.y,position.z);
}

static void (__cdecl* stockOriginalWorldActivation)();
static void __cdecl StockReplacementActivate(){
 const auto flow=*reinterpret_cast<const unsigned*>(0x925E90);
 stockOriginalWorldActivation();
 if(flow==5&&*reinterpret_cast<const unsigned*>(0x925E90)==6&&!stockReplacementBeforeSpawn){
  stockReplacementResumePending=true;
  stockReplacementResumeStarted=GetTickCount();
  Log("ZL_REPLACEMENT_RESUME_ARMED");
 }
}

static void InstallStockReplacementResume(){
 auto target=reinterpret_cast<void*>(0x6627E0);
 const BYTE guard[]={0xA1,0x14,0x2C,0x9B,0,0x85,0xC0,0xC7,0x05,0x90,0x5E,0x92,0,6,0,0,0};
 if(memcmp(target,guard,sizeof(guard))||MH_CreateHook(target,StockReplacementActivate,
       reinterpret_cast<void**>(&stockOriginalWorldActivation))!=MH_OK){
  Log("ZL_REPLACEMENT_RESUME_REFUSED activation signature");
  return;
 }
 if(MH_EnableHook(target)!=MH_OK){
  MH_RemoveHook(target);
  Log("ZL_REPLACEMENT_RESUME_REFUSED activation hook");
  return;
 }
 Log("ZL_REPLACEMENT_RESUME_ACTIVE");
}

static void StockWarp(){
 if(stockReplacement){
  if(!stockReplacementSpawn)return;
  const auto site=*stockReplacementSpawn;
  auto body=StockWarpBody();
  if(!body)return;
  stockReplacementSpawn.reset();
  stockReplacementBeforeSpawn=false;
  RayHit ground;
  if(!StockReplacementHasGround({site.x,site.y,site.z},ground)){
   Log("ZL_REPLACEMENT_SPAWN_REFUSED no surface at %.3f,%.3f,%.3f",site.x,site.y,site.z);return;
  }
  using namespace NFSPluginSDK::MW05;
  // The rigid body uses the game's native Z-up pose. The WMC contact bank
  // stores the same point in (north, height, east) order.
  const UMath::Vector3 before=body->GetPosition(),target{site.z,site.x,ground.point.y+.8f},zero{};
  UMath::Matrix4 heading{};
  auto m=reinterpret_cast<float*>(&heading);
  // SetOrientation consumes a Y-up basis even though SetPosition uses Z-up.
  m[0]=m[10]=site.fz;m[2]=-site.fx;m[8]=site.fx;m[5]=m[15]=1.f;
  body->SetPosition(target);
  auto orientation=(*reinterpret_cast<void***>(body))[28];
  if(orientation==reinterpret_cast<void*>(0x696D90))
   reinterpret_cast<void(__thiscall*)(IRigidBody*,const UMath::Matrix4&)>(orientation)(body,heading);
  body->SetLinearVelocity(zero);
  body->SetAngularVelocity(zero);
  Log("ZL_REPLACEMENT_SPAWN native=%.3f,%.3f,%.3f floor=%.3f before=%.3f,%.3f,%.3f",
           target.x,target.y,target.z,ground.point.y,before.x,before.y,before.z);
  return;
 }
 const DWORD now = GetTickCount();
 // Test hook: ZL_STOCK_AUTOWARP cycles the registered sites without keyboard
 // input so a headless run can capture each district.
 static const bool autoWarp = GetEnvironmentVariableA("ZL_STOCK_AUTOWARP", nullptr, 0) > 0;
 static DWORD autoNext = 0;
 bool pressed = false;
 if(autoWarp){
  if(autoNext == 0)autoNext = now + 6000;
  if(now >= autoNext){ pressed = true; autoNext = now + 5000; }
 }else{
  DWORD foreground = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
  const bool down = (GetAsyncKeyState(VK_DELETE) & 0x8000) != 0;
  pressed = down && !stockWarpHeld && foreground == GetCurrentProcessId();
  stockWarpHeld = down;
 }
  if(pressed && !stockSites.empty()){
   const StockSite site = stockSites[stockWarpIndex % stockSites.size()];
   const unsigned index = stockWarpIndex++;
   NFSPluginSDK::MW05::UMath::Vector3 target{site.x, site.y, site.z};
   bool moved = false;
   float beforeX = 0.f, beforeY = 0.f, beforeZ = 0.f;
   auto players = *reinterpret_cast<NFSPluginSDK::MW05::IPlayer***>(0x92D87C);
   unsigned playerCount = *reinterpret_cast<unsigned*>(0x92D884);
   if(players && playerCount <= 8)
    for(unsigned i = 0; i < playerCount; ++i){
     auto player = players[i];
     if(!player || !player->IsLocal())continue;
     const auto& before = player->GetPosition();
     beforeX = before.x; beforeY = before.y; beforeZ = before.z;
     if(auto sim = player->GetSimable()){
      auto vehicle = reinterpret_cast<NFSPluginSDK::MW05::IVehicle*>(reinterpret_cast<BYTE*>(sim) + 0x80);
      NFSPluginSDK::MW05::UMath::Vector3 direction{0.f, 0.f, 1.f};
      moved = vehicle->SetVehicleOnGround(target, direction);
     }
     break;
    }
   // The first placement can be refused while the vehicle is still settling; keep
   // the request for a moment and re-issue it until the player actually moves.
   const float dx = beforeX - site.x, dz = beforeZ - site.z;
   stockWarpActive = !moved;
   if(stockWarpActive){
    stockWarpTarget = target;
    stockWarpSiteForward = {0.f, 0.f, 1.f};
    stockWarpTriesLeft = 90;
   }
  } else if(stockWarpActive && stockWarpTriesLeft > 0){
   --stockWarpTriesLeft;
   auto players = *reinterpret_cast<NFSPluginSDK::MW05::IPlayer***>(0x92D87C);
   unsigned playerCount = *reinterpret_cast<unsigned*>(0x92D884);
   if(players && playerCount <= 8)
    for(unsigned i = 0; i < playerCount; ++i){
     auto player = players[i];
     if(!player || !player->IsLocal())continue;
     if(auto sim = player->GetSimable()){
      auto vehicle = reinterpret_cast<NFSPluginSDK::MW05::IVehicle*>(reinterpret_cast<BYTE*>(sim) + 0x80);
      if(vehicle->SetVehicleOnGround(stockWarpTarget, stockWarpSiteForward)) stockWarpTriesLeft = 0;
     }
     break;
    }
   if(stockWarpTriesLeft == 0) stockWarpActive = false;
  }
}
