#pragma once

#include "StockTeleport.h"
#include "../../format/CollisionAddon.h"

// Mount the city that was compiled for this Rockport master. The stock stream
// and all of its original scenery remain under the game's own streaming system.
static bool OpenStockCity(){
 using namespace w2v2disk;
 try {
  const auto dir=std::filesystem::path(root)/"ZL.StockRockport";
  File f(dir/"mount.json");
  auto mount=parse(f.read(0,f.size,1024*1024),1024*1024);
  keys(mount,{"schema","baseBuildId","buildId","indexSha256"});
  need(uintv(mount.at("schema"))==1,"stock package schema");
  auto index=str(mount.at("indexSha256"),64);
  need(IsPublicDigest(index),"city index digest");
  v2Store.open(dir/"World",index,true);
 const auto def=parse(SourceBytes(1,"world-definition"),8*1024*1024);
  need(def.at("runtime")=="ZL.StockRockport" && mount.at("buildId")==v2Store.buildId &&
       def.at("baseBuildId")==mount.at("baseBuildId"),"stock city identity");
  File active(std::filesystem::path(root)/"TRACKS"/"L2RA.BUN");
  auto digest=active.fullHash();
  if(std::filesystem::exists(dir/"replacement.json")){
   File receipt(dir/"replacement.json");
   const auto replacement=parse(receipt.read(0,receipt.size,4096),4096);
   keys(replacement,{"schema","build","spawn","roadSha256"});
   File roads(std::filesystem::path(root)/"update"/"TRACKS"/"L2RA.BUN");
   const auto roadDigest=roads.fullHash();
   need(uintv(replacement.at("schema"))==1&&replacement.at("build")==v2Store.buildId&&
        replacement.at("roadSha256")==roadDigest&&
        (digest==str(mount.at("baseBuildId"),64)||digest==roadDigest),"world replacement layout identity");
   const auto& p=replacement.at("spawn");vec(p,5);
   stockReplacementSpawn=StockSite{float(number(p[0])),float(number(p[1])),float(number(p[2])),
      float(number(p[3])),float(number(p[4]))};
   stockReplacementStart=stockReplacementSpawn;
   stockReplacement=true;
  }
  for(const auto& row:def.at("placements")){
   // Every added district registers its seat point; Del walks this list in order.
   if(row.contains("safehouse")){
    auto p=row.at("safehouse");vec(p,3);
    stockSites.push_back(StockSite{float(number(p[0])),float(number(p[1])),float(number(p[2]))});
   }
   if(row.at("assembly")!="ug2-bayview")continue;
   need(!bayviewSafehouse,"duplicate safehouse");
   auto p=row.at("safehouse"),d=row.at("safehouseForward");
   vec(p,3);vec(d,2);
   bayviewSafehouse=std::array<float,3>{float(number(p[0])),float(number(p[1])),float(number(p[2]))};
   bayviewForward={float(number(d[0])),float(number(d[1]))};
  }
  if(bayviewSafehouse){
   File receipt(dir/"road-overlay.json");
   auto road=parse(receipt.read(0,receipt.size,128*1024),128*1024);
   File roads(std::filesystem::path(root)/"update"/"TRACKS"/"L2RA.BUN");
   need(road.at("build")==v2Store.buildId && road.at("result")==roads.fullHash(),"city traffic layout identity");
   need(digest==str(mount.at("baseBuildId"),64) || digest==str(road.at("result"),64),"Rockport base layout");
  }else if(!stockReplacement)need(digest==str(mount.at("baseBuildId"),64),"Rockport base layout");
  for(const auto& [id,_]:v2Store.pages()){
   need(id>=60000 && id<65535,"stock addon page range");
   const auto& m=v2Store.page(id).meta;
   auto& h=sections[id].header;h.magic=Magic;h.version=Version;h.section=id;
   h.meshes=unsigned(uintv(m.at("sourceMeshCount")));h.vertices=unsigned(uintv(m.at("sourceVertexCount")));h.indices=unsigned(uintv(m.at("sourceIndexCount")));
   const auto& box=m.at("bounds");vec(box,6);
    const float wx0=float(number(box[0])),wy0=float(number(box[1])),wz0=float(number(box[2]));
    const float wx1=float(number(box[3])),wy1=float(number(box[4])),wz1=float(number(box[5]));
    // Page metadata stores world bounds (x, y up, z). The runtime compares section
    // headers in camera axes (x, -y, z), so negate y and swap those extents; a sign
    // flip here made every page look about 1 km away and nothing streamed.
   // Metadata bounds may already be in camera axes (negative up) or in world
   // axes (positive up). Normalise to the camera axes the selector compares.
   const bool worldUp=!stockReplacement&&(wy0>0.f||wy1>0.f);
   h.minimum.x=wx0;h.minimum.y=worldUp?-wy1:wy0;h.minimum.z=wz0;
   h.maximum.x=wx1;h.maximum.y=worldUp?-wy0:wy1;h.maximum.z=wz1;
   if(id==60000||id==60084)Log("STOCK_PAGE id=%u bounds=%.1f,%.1f,%.1f-%.1f,%.1f,%.1f",id,h.minimum.x,h.minimum.y,h.minimum.z,h.maximum.x,h.maximum.y,h.maximum.z);
  }
  zlAssemblyMaterials=SourceBytes(11,"effective-materials");readEffectiveMaterials(zlAssemblyMaterials);
  zlAssemblyMaterialSha=sha(zlAssemblyMaterials);
  unsigned contactCount=0;
  if(v2Store.bundle().find(60,"collision")){
   const auto banks=def.contains("contactBanks")?uintv(def.at("contactBanks")):1;
   need(banks>=1&&banks<=8,"city contact bank count");
   B contacts;
   for(unsigned bank=0;bank<banks;++bank){
    const auto e=v2Store.find(60,bank?"collision/"+std::to_string(bank):"collision");
    auto bytes=v2Store.read(e);Record record;record.kind=e.kind;record.source=e.key;record.meta=e.meta;record.count=e.count;record.stride=e.stride;
    wmc(record,bytes);
    contacts=bank?w2collision::combine(contacts,bytes):std::move(bytes);
   }
   contactCount=r32(contacts,8);
   need(collision.LoadBytes(contacts,contactCount),"city contact bank");
   Log("ZL_STOCK_CONTACT_BANKS count=%u faces=%u",unsigned(banks),contactCount);
  }
  stockKantoProps=stockReplacement&&v2Store.bundle().find(61,"native/kanto-prop-config")!=nullptr;
  if(stockKantoProps){
   const auto config=SourceBytes(61,"native/kanto-prop-config");
   need(config.size()==8,"KANTO fixture config");
   const auto version=r32(config,0),count=r32(config,4);
   need((version==1&&count<=64)||(version==2&&count<=100000),"KANTO fixture config version or count");
   if(version==2){
    need(count>0,"Empty KANTO fixture catalogue");
    ReadKantoFixtureRanges(count);
    stockKantoWorldFixtures=true;
    Log("KANTO_WORLD_FIXTURES count=%u ranges=%u",count,unsigned(kantoFixtureRanges.size()));
   }
  }
  if(bayviewSafehouse||stockKantoProps){
  const auto vault=SourceBytes(62,"native-vault/prop-attributes.bin");
  File original(std::filesystem::path(root)/"GLOBAL"/"attributes.bin");
  public_pursuit_overlay::Prepare(original.read(0,original.size,16*MiB),vault);
  for(const auto& r:public_pursuit_overlay::additions){
   need(r.cls==0xce70d7db,"unexpected city attribute class");sourcePropAttributes.insert(r.key);
  }
  sourceCarbonPursuit=true;
  }
  zlAssemblyStore=&v2Store;
   // The added pages carry no game zone; admit them to the draw selection.
   stockAssemblyDraw=true;
  InstallZlAssemblyMaterials();
  LoadBayviewLights();
  LoadBayviewVisibility();
  environmentInstalled=!envMaterials.empty();
  Log("ZL_STOCK_CITY_READY pages=%u contacts=%u attributes=%u",unsigned(sections.size()),contactCount,unsigned(sourcePropAttributes.size()));
  return true;
 }catch(const std::exception& e){zlAssemblyStore=nullptr;Log("ZL_STOCK_CITY_REFUSED %s",e.what());return false;}
}
