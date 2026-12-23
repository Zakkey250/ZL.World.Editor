#pragma once

// The owner keeps each native icon record at a stable address for the full
// game session. Position is Z-up for graphics and Y-up for vehicle navigation.
struct StockSafehouse {
 EventIcon icon;
 Vec3 entrance, exit, forward;
};
static std::vector<StockSafehouse> stockSafehouses;
static int stockSafehousePrompt=-1,stockSafehouseReturn=-1;
static bool stockSafehouseExitRead=false,stockSafehouseEnabled=false;
static unsigned** (__thiscall* stockSafehouseCommand)(void*,unsigned**);
static void (__thiscall* stockSafehouseExit)(void*,Vec3*,Vec3*);

static bool StockSafehouseRoaming(){
 auto race=NFSPluginSDK::MW05::GRaceStatus::Get();
 return race&&race->mPlayMode==NFSPluginSDK::MW05::GRaceStatus::PlayMode::Roaming;
}

static void ReleaseStockSafehouseRings(){
 for(auto& site:stockSafehouses){
  auto& marker=site.icon;
  if(marker.model||marker.emitter||(marker.flags&4))
   reinterpret_cast<void(__thiscall*)(EventIcon*)>(0x5E5A00)(&marker);
 }
}

static bool StockSafehouseContext(void*& menu,int& nearest){
 auto manager=*reinterpret_cast<BYTE**>(0x91E00C);
 if(!manager||!manager[0x118]||!StockSafehouseRoaming())return false;
 auto players=*reinterpret_cast<NFSPluginSDK::MW05::IPlayer***>(0x92D87C);
 const unsigned count=*reinterpret_cast<const unsigned*>(0x92D884);
 if(!players||count>8)return false;
 for(unsigned i=0;i<count;++i){
  auto player=players[i];
  if(!player||!player->IsLocal()||!player->GetSimable())continue;
  auto hud=reinterpret_cast<BYTE*>(player->GetHud());
  if(!hud)return false;
  menu=reinterpret_cast<void*(__thiscall*)(void*,void*)>(0x5D59F0)(
      *reinterpret_cast<void**>(hud+4),reinterpret_cast<void*>(0x5659C0));
  if(!menu||*reinterpret_cast<unsigned*>(menu)!=0x8A24F8)return false;
  if(!manager[0x2CE]||!reinterpret_cast<bool(__cdecl*)()>(0x5EC040)())return true;
  Vec3 pos;
  memcpy(&pos,&player->GetPosition(),sizeof(pos));
  float closest=16.f;
  for(size_t ordinal=0;ordinal<stockSafehouses.size();++ordinal){
   auto d=Sub(pos,stockSafehouses[ordinal].entrance);
   float distance=d.x*d.x+d.z*d.z;
   if(std::abs(d.y)<2.f&&distance<closest){closest=distance;nearest=int(ordinal);}
  }
  return true;
 }
 return false;
}

static bool OwnStockSafehousePrompt(const void* menu){
 auto data=static_cast<const BYTE*>(menu);
 return stockSafehousePrompt>=0&&!*reinterpret_cast<const unsigned*>(data+0x18)&&
        *reinterpret_cast<const void* const*>(data+0x14)==reinterpret_cast<const void*>(0x8A055C);
}

static unsigned** __fastcall StockSafehouseCommand(void* self,void*,unsigned** out){
 auto result=stockSafehouseCommand(self,out);
 if(!stockSafehouseEnabled||_ReturnAddress()!=reinterpret_cast<void*>(0x57C742)||!out||!*out||**out!=46)return result;
 __try{
  int nearest=-1;void* menu=nullptr;
  if(StockSafehouseContext(menu,nearest)&&nearest>=0&&nearest==stockSafehousePrompt&&OwnStockSafehousePrompt(menu)){
   stockSafehouseReturn=nearest;stockSafehouseExitRead=false;
   const auto& site=stockSafehouses[size_t(nearest)];
   stockReplacementSafehouseExit=StockSite{site.exit.x,site.exit.y,site.exit.z,site.forward.x,site.forward.z};
   ReleaseStockSafehouseRings();
   const auto before=*reinterpret_cast<unsigned*>(0x920390);
   reinterpret_cast<void(__thiscall*)(void*)>(0x58C640)(menu);
   if(before==*reinterpret_cast<unsigned*>(0x920390)){
    stockSafehouseReturn=-1;
    stockReplacementSafehouseExit.reset();
   }
   Log("ZL_SAFEHOUSE_ENTRY index=%d queued=%u",nearest,stockSafehouseReturn>=0);
   *out=nullptr;
  }
 }__except(EXCEPTION_EXECUTE_HANDLER){
  stockSafehouseEnabled=false;Log("ZL_SAFEHOUSE_REFUSED native entry");
 }
 return result;
}

static void __fastcall StockSafehouseExit(void* self,void*,Vec3* pos,Vec3* forward){
 if(!stockSafehouseEnabled||!pos||!forward){
  stockSafehouseExit(self,pos,forward);return;
 }
 if(stockSafehouseReturn>=0){
  const auto& site=stockSafehouses[size_t(stockSafehouseReturn)];
  *pos=site.exit;
  *forward=site.forward;
  stockSafehouseExitRead=true;
  Log("ZL_SAFEHOUSE_EXIT index=%d",stockSafehouseReturn);
  return;
 }
 stockSafehouseExit(self,pos,forward);
 if(stockReplacementBeforeSpawn||!stockReplacementStart||
    _ReturnAddress()!=reinterpret_cast<void*>(0x73394F))return;
 RayHit ground;
 if(StockReplacementHasGround(*pos,ground))return;
 const auto& start=*stockReplacementStart;
 if(!StockReplacementHasGround({start.x,start.y,start.z},ground))return;
 const auto native=*pos;
 *pos=ground.point;
 pos->y+=.2f;
 *forward={start.fx,0,start.fz};
 stockReplacementFirstDrive=0;
 Log("ZL_SAFEHOUSE_NATIVE_EXIT redirected=1 before=%.3f,%.3f,%.3f after=%.3f,%.3f,%.3f",
     native.x,native.y,native.z,pos->x,pos->y,pos->z);
}

static int(__thiscall* stockSafehouseMap)(void*,EventIcon**,void*);
static int __fastcall StockSafehouseMap(void* self,void*,EventIcon** output,void* player){
 int count=stockSafehouseMap(self,output,player);
 if(!stockSafehouseEnabled||!output||count<0||count>200||!StockSafehouseRoaming()||
    !static_cast<const BYTE*>(self)[0x2CF])return count;
 const int native=count;
 // The radar has eight icon slots. Append nearby rings first.
 std::array<std::pair<float,EventIcon*>,12> candidates{};
 unsigned used=0;
 for(auto& site:stockSafehouses){
  const auto d=Sub(site.icon.position,cameraPosition);
  candidates[used++]={Dot(d,d),&site.icon};
 }
 std::sort(candidates.begin(),candidates.begin()+used,
           [](auto a,auto b){return a.first<b.first;});
 for(unsigned i=0;i<used&&count<200;++i){
  auto* marker=candidates[i].second;
  marker->flags|=3;
  output[count++]=marker;
 }
 static bool logged=false;
 if(!logged&&count>native){logged=true;Log("ZL_SAFEHOUSE_MAP added=%u",count-native);}
 return count;
}

static void TickStockSafehouses(){
 if(!stockSafehouseEnabled)return;
 __try{
  auto manager=*reinterpret_cast<const BYTE**>(0x91E00C);
  if(*reinterpret_cast<const unsigned*>(0x925E90)!=6||!manager||!manager[0x118]||!StockSafehouseRoaming()){
   stockSafehousePrompt=-1;return;
  }
  if(stockSafehouseExitRead&&!stockReplacementResumePending&&!stockReplacementSpawn){
   stockSafehouseExitRead=false;
   stockSafehouseReturn=-1;
   stockReplacementSafehouseExit.reset();
  }
  if(stockSafehouseReturn>=0)return;
  for(auto& site:stockSafehouses){
   auto& marker=site.icon;
   auto d=Sub(marker.position,cameraPosition);
   const bool visible=manager[0x2CF]&&Dot(d,d)<220.f*220.f;
   if(!visible){
    if(marker.model||marker.emitter||(marker.flags&4))
     reinterpret_cast<void(__thiscall*)(EventIcon*)>(0x5E5A00)(&marker);
    continue;
   }
   marker.flags|=3;
   const auto* info=reinterpret_cast<const unsigned*>(0x8F5A58)+3*marker.type;
   if(!(marker.flags&4)||(info[1]&&!marker.model)||(info[2]&&!marker.emitter)){
    auto model=marker.model,emitter=marker.emitter;
    reinterpret_cast<void(__thiscall*)(EventIcon*)>(0x5EC270)(&marker);
    if(model!=marker.model||emitter!=marker.emitter){
     marker.flags&=~8u;
     Log("ZL_SAFEHOUSE_RING model=%u emitter=%u at=%.2f,%.2f,%.2f",
         marker.model!=nullptr,marker.emitter!=nullptr,marker.position.x,marker.position.y,marker.position.z);
    }
   }
   if(!(marker.flags&8))reinterpret_cast<void(__thiscall*)(EventIcon*)>(0x5E5BB0)(&marker);
  }
  int nearest=-1;void* menu=nullptr;
  if(!StockSafehouseContext(menu,nearest)||nearest==stockSafehousePrompt)return;
  if(OwnStockSafehousePrompt(menu))reinterpret_cast<void(__thiscall*)(void*)>(0x57BEA0)(menu);
  stockSafehousePrompt=nearest;
  if(nearest>=0){
   reinterpret_cast<void(__thiscall*)(void*,const char*)>(0x57BDE0)(menu,reinterpret_cast<const char*>(0x8A055C));
   Log("ZL_SAFEHOUSE_PROMPT index=%d",nearest);
  }
 }__except(EXCEPTION_EXECUTE_HANDLER){
  stockSafehouseEnabled=false;Log("ZL_SAFEHOUSE_REFUSED native update");
 }
}

static void InitStockSafehouses(){
 using namespace w2v2disk;
 try{
  const auto path=std::filesystem::path(root)/"ZL.StockRockport"/"safehouses.json";
  if(!std::filesystem::exists(path))return;
  File file(path);
  const auto doc=parse(file.read(0,file.size,16384),16384);
  keys(doc,{"schema","build","sites"});
  need(doc.at("schema")==1&&doc.at("build")==v2Store.buildId,"safehouse build");
  const auto& sites=doc.at("sites");
  need(sites.is_array()&&!sites.empty()&&sites.size()<=12,"safehouse count");
  const auto point=[](const J& row){
   vec(row,3);
   const Vec3 p{float(number(row[0])),float(number(row[1])),float(number(row[2]))};
   need(std::abs(p.x)<30000&&std::abs(p.z)<30000&&std::abs(p.y)<1500,"safehouse bounds");
   RayHit hit;
   need(collision.Ray({p.x,p.y+2,p.z},{p.x,p.y-3,p.z},hit,true)&&hit.normal.y>.85f,"safehouse ground");
   return hit.point;
  };
  std::vector<StockSafehouse> validated;
  for(const auto& site:sites){
   keys(site,{"entrance","exit","forward"});
   const auto entrance=point(site.at("entrance"));
   auto exit=point(site.at("exit"));
   exit.y+=.2f;
   const auto& aim=site.at("forward");vec(aim,2);
   Vec3 forward{float(number(aim[0])),0,float(number(aim[1]))};
   const auto length=std::sqrt(Dot(forward,forward));
   need(length>.9f&&length<1.1f,"safehouse exit direction");
   validated.push_back({{8,3,-1,-1,nullptr,nullptr,{entrance.z,-entrance.x,entrance.y},0,0},entrance,exit,forward});
  }
  struct Hook {unsigned address;void* detour;void** original;std::initializer_list<BYTE> guard;};
  const Hook hooks[]={
   {0x5E4940,reinterpret_cast<void*>(StockSafehouseMap),reinterpret_cast<void**>(&stockSafehouseMap),{0x81,0xEC,0x4C,0x06,0,0,0xA1}},
   {0x633DC0,reinterpret_cast<void*>(StockSafehouseCommand),reinterpret_cast<void**>(&stockSafehouseCommand),{0x83,0x39,0,0x7E,0x13,0x8B,0x41,0x08}},
   {0x5E4DF0,reinterpret_cast<void*>(StockSafehouseExit),reinterpret_cast<void**>(&stockSafehouseExit),{0x6A,0xFF,0x68,0x88,0x51,0x87,0,0x64,0xA1}}
  };
  for(const auto& hook:hooks)
   need(!memcmp(reinterpret_cast<void*>(hook.address),hook.guard.begin(),hook.guard.size()),"safehouse native guard");
  unsigned created=0;
  for(const auto& hook:hooks){
   auto addr=reinterpret_cast<void*>(hook.address);
   if(MH_CreateHook(addr,hook.detour,hook.original)!=MH_OK)break;
   ++created;
   if(MH_QueueEnableHook(addr)!=MH_OK)break;
   if(created==std::size(hooks)&&MH_ApplyQueued()==MH_OK){
    stockSafehouses=std::move(validated);stockSafehouseEnabled=true;
    Log("ZL_SAFEHOUSES_ACTIVE count=%u",unsigned(stockSafehouses.size()));
    return;
   }
  }
  for(unsigned i=0;i<created;++i)MH_RemoveHook(reinterpret_cast<void*>(hooks[i].address));
  need(false,"safehouse native hooks");
 }catch(const std::exception& error){Log("ZL_SAFEHOUSE_REFUSED %s",error.what());}
}
