#pragma once
#include "TriCityOpaqueFacades.generated.h"

// Explicitly opted-in UC addon mount.
static void LoadTriCityBayTrial(w2v2disk::B& baseCollision) {
 using namespace w2v2disk;
 try {
  const auto directory=std::filesystem::path(root)/"W2CMWPublic"/"AddOns"/"TriCityBay";
  if(!std::filesystem::exists(directory/"mount.json")) return;
  File file(directory/"mount.json");
  auto mount=parse(file.read(0,file.size,4096),4096);
  std::string collisionSha, roadMasterSha;
  if(mount.contains("collisionSha256")){
   collisionSha=str(mount.at("collisionSha256"),64);
   need(IsPublicDigest(collisionSha),"Tri-City Bay collision identity");
   mount.erase("collisionSha256");
  }
  if(mount.contains("roadMasterSha256")){
   roadMasterSha=str(mount.at("roadMasterSha256"),64);
   need(IsPublicDigest(roadMasterSha),"Tri-City Bay road master identity");
   mount.erase("roadMasterSha256");
   File master(std::filesystem::path(root)/"TRACKS"/"L2RA.BUN");
   need(master.size<=16*MiB&&master.fullHash()==roadMasterSha,"Tri-City Bay road master fingerprint mismatch");
  }
  if(mount.contains("appearanceSha256")){
   const auto appearanceSha=str(mount.at("appearanceSha256"),64);
   File appearance(directory/"appearance.bin");
   need(IsPublicDigest(appearanceSha)&&appearance.size<=2*MiB&&appearance.fullHash()==appearanceSha,
        "Tri-City Bay appearance fingerprint");
   mount.erase("appearanceSha256");
  }
  keys(mount,{"schema","baseBuildId","buildId","indexSha256"});
  const auto build=str(mount.at("buildId"),64), index=str(mount.at("indexSha256"),64);
  need(uintv(mount.at("schema"))==1&&mount.at("baseBuildId")==v2Store.buildId&&
       IsPublicDigest(build)&&IsPublicDigest(index),"Tri-City Bay mount identity");
  auto store=std::make_unique<w2source::SourceStore>();
  store->open(directory/"World",index,true);
  need(store->buildId==build&&v2Store.indexBytes+store->indexBytes<=128*MiB,
       "Tri-City Bay index identity or memory budget");
  const auto definition=parse(store->read(store->find(1,"world-definition")),65536);
  need(definition.at("runtime")=="TriCityBay"&&definition.at("world")=="L8R_MW2"&&
       definition.at("baseBuildId")==v2Store.buildId&&definition.at("staticPreviewReady")==true&&
       uintv(definition.at("sectionOffset"))==32768,"Tri-City Bay world definition");
  need(definition.contains("bridgeConnector")==!collisionSha.empty(),"Tri-City Bay bridge collision completeness");
  auto bank=store->read(store->find(11,"effective-materials"));
  const auto base=readEffectiveMaterials(v2CachedMaterials);
  const auto addon=readEffectiveMaterials(bank);
  for(const auto& frame:addon.at("frames")){
   const unsigned id=unsigned(uintv(frame));
   need(store->texture(id)&&addon.at("materials").contains(std::to_string(id)),"Tri-City Bay animation texture closure");
  }
  const auto& baseMaterials=base.at("materials");
  for(auto it=addon.at("materials").begin();it!=addon.at("materials").end();++it) {
   const auto hash=static_cast<unsigned>(std::stoul(it.key()));
   need(hash&&!baseMaterials.contains(it.key())&&!v2Store.texture(hash)&&
        !v2Store.originalUnavailableTexture(hash)&&store->texture(hash),"Tri-City Bay material collision");
  }
  std::map<unsigned,Section> added;
  for(const auto& [id,unused]:store->pages()) {
   need(id>=32768&&id<=65535&&!sections.count(id),"Tri-City Bay section collision or range");
   const auto& entry=store->page(id);
   Header header{};
   header.magic=Magic;
   header.version=Version;
   header.section=id;
   header.meshes=unsigned(uintv(entry.meta.at("sourceMeshCount")));
   header.vertices=unsigned(uintv(entry.meta.at("sourceVertexCount")));
   header.indices=unsigned(uintv(entry.meta.at("sourceIndexCount")));
   const auto& bounds=entry.meta.at("bounds");
   need(bounds.is_array()&&bounds.size()==6,"Tri-City Bay section bounds");
   float* target=&header.minimum.x;
   for(unsigned i=0;i<6;++i) {
    const double coordinate=number(bounds.at(i));
    need(std::abs(coordinate)<100000,"Tri-City Bay section coordinate");
    target[i]=float(coordinate);
   }
   for(unsigned i=0;i<3;++i) need(target[i]<=target[i+3],"Tri-City Bay inverted bounds");
   added[id].header=header;
  }
  B mergedCollision;
  unsigned extraTriangles=0;
  if(!collisionSha.empty()) {
   File file(directory/"collision.wmc");
   auto extra=file.read(0,file.size,72*MiB);
   need(sha(extra)==collisionSha,"Tri-City Bay collision fingerprint mismatch");
   Record record;
   record.count=r32(extra,8);
   record.stride=44;
   record.meta={{"triangleCount",record.count},{"nodeCount",r32(extra,12)},{"surfaceCount",r32(extra,16)}};
   wmc(record,extra);
   extraTriangles=record.count;
   mergedCollision=w2collision::combine(baseCollision,extra);
  }
  const auto count=added.size();
  triCityBayMaterialSha=sha(bank);
  triCityBayMaterials=std::move(bank);
  triCityBayStore=std::move(store);
  sections.merge(added);
  if(!mergedCollision.empty())baseCollision=std::move(mergedCollision);
  if(worldLogEnabled) Log("TRI_CITY_BAY_MOUNT build=%s pages=%u collision_triangles=%u",build.c_str(),unsigned(count),extraTriangles);
 } catch(const std::exception& error) {
  if(worldLogEnabled) Log("TRI_CITY_BAY_MOUNT_REFUSED reason=%s",error.what());
  throw;
 }
}

static void InstallTriCityBayMaterials() {
 const auto bytes=std::move(triCityBayMaterials);
 if(bytes.empty()) return;
 const bool legacyFacades = triCityBayStore && triCityBayStore->buildId == ucFacadeWorld;
 for(unsigned i=0;i<w2v2disk::r32(bytes,12);++i) {
  const auto at=128+std::size_t(i)*88;
  const auto hash=w2v2disk::r32(bytes,at);
  Material material;
  EnvironmentMaterial environment;
  memcpy(&material,bytes.data()+at+4,sizeof(material));
  memcpy(&environment,bytes.data()+at+20,sizeof(environment));
  if (legacyFacades && material.usage == 0 && material.blend == 1 &&
      std::binary_search(std::begin(ucOpaqueFacadeIds), std::end(ucOpaqueFacadeIds), hash))
   material.blend = 0;
  materials.emplace(hash,material);
  envMaterials.emplace(hash,environment);
 }
 std::size_t at=128+std::size_t(w2v2disk::r32(bytes,12))*88;
 for(unsigned i=0;i<w2v2disk::r32(bytes,16);++i){
  EnvironmentAnimation animation{w2v2disk::r32(bytes,at),w2v2disk::r32(bytes,at+4),{}};
  const unsigned count=w2v2disk::r32(bytes,at+8),index=unsigned(envAnimations.size());
  at+=12;
  for(unsigned j=0;j<count;++j,at+=4){
   const unsigned hash=w2v2disk::r32(bytes,at);
   animation.frames.push_back(hash);
   envFrames.emplace(hash,std::make_pair(index,j));
  }
  envAnimations.push_back(std::move(animation));
 }
}
