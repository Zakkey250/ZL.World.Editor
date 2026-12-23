#pragma once

static void LoadZlAssembly(w2v2disk::B& baseCollision) {
 using namespace w2v2disk;
 try {
  auto folder=std::filesystem::path(root)/"ZL.World.Loader"/"Assembly";
  const char* runtime="ZL.World.Loader";
  bool bayview=false;
#ifdef ZL_W2C_BAYVIEW
  const auto bayviewFolder=std::filesystem::path(root)/"W2CMWPublic"/"AddOns"/"Bayview";
  bayview=std::filesystem::exists(bayviewFolder/"mount.json");
  if(bayview){
   need(!std::filesystem::exists(folder/"mount.json"),"both W2C assembly mounts are present");
   folder=bayviewFolder;
   runtime="W2CMWPublic/Bayview";
  }
#endif
  if(!std::filesystem::exists(folder/"mount.json"))return;
  File file(folder/"mount.json");
  const auto mount=parse(file.read(0,file.size,1024*1024),1024*1024);
  keys(mount,{"schema","baseBuildId","buildId","indexSha256"});
  const auto build=str(mount.at("buildId"),64),index=str(mount.at("indexSha256"),64);
  need(uintv(mount.at("schema"))==1&&mount.at("baseBuildId")==v2Store.buildId&&
       IsPublicDigest(build)&&IsPublicDigest(index),"ZL assembly mount identity");
  auto store=std::make_unique<w2source::SourceStore>();
  store->open(folder/"World",index,true);
  need(store->buildId==build&&store->indexBytes+v2Store.indexBytes+
       (triCityBayStore?triCityBayStore->indexBytes:0)+(worldUnitedStore?worldUnitedStore->indexBytes:0)<=128*MiB,
       "ZL assembly index identity or budget");
 const auto definition=parse(store->read(store->find(1,"world-definition")),8*1024*1024);
  need(definition.at("runtime")==runtime&&definition.at("baseBuildId")==v2Store.buildId,
       "ZL assembly world definition");
#ifdef ZL_W2C_BAYVIEW
  std::optional<std::array<float,3>> safehouse;
  std::array<float,2> forward{0,1};
  if(bayview)for(const auto& placement:definition.at("placements")){
   if(placement.at("assembly")!="ug2-bayview")continue;
   const auto& point=placement.at("safehouse");
   vec(point,3);need(!safehouse,"duplicate Bayview safehouse");
   std::array<float,3> p{};
   for(unsigned i=0;i<3;++i){p[i]=float(number(point.at(i)));need(std::abs(p[i])<100000,"Bayview safehouse bounds");}
   safehouse=p;
   if(placement.contains("safehouseForward")){
    const auto& f=placement.at("safehouseForward");vec(f,2);
    forward={float(number(f[0])),float(number(f[1]))};
    need(std::abs(std::hypot(forward[0],forward[1])-1.f)<.001f,"Bayview safehouse heading");
   }
  }
  need(!bayview||safehouse.has_value(),"missing Bayview safehouse");
#endif
  auto bank=store->read(store->find(11,"effective-materials"));
  const auto base=readEffectiveMaterials(v2CachedMaterials);
  const auto states=readEffectiveMaterials(bank);
  for(auto it=states.at("materials").begin();it!=states.at("materials").end();++it){
   const auto id=static_cast<unsigned>(std::stoul(it.key()));
   need(id&&!base.at("materials").contains(it.key())&&!v2Store.texture(id)&&store->texture(id)&&
        !v2Store.originalUnavailableTexture(id)&&(!triCityBayStore||!triCityBayStore->texture(id))&&
        (!worldUnitedStore||!worldUnitedStore->texture(id)),"ZL assembly material identity conflict");
  }
  std::map<unsigned,Section> additions;
  for(const auto& [id,unused]:store->pages()){
   need(id>=60000&&id<65535&&!sections.count(id),"ZL assembly section identity conflict");
   const auto& entry=store->page(id);
   auto& h=additions[id].header;
   h.magic=Magic;h.version=Version;h.section=id;
   h.meshes=unsigned(uintv(entry.meta.at("sourceMeshCount")));
   h.vertices=unsigned(uintv(entry.meta.at("sourceVertexCount")));
   h.indices=unsigned(uintv(entry.meta.at("sourceIndexCount")));
   const auto& bounds=entry.meta.at("bounds");
   vec(bounds,6);
   float* output=&h.minimum.x;
   for(unsigned i=0;i<6;++i){
    double x=number(bounds.at(i));
    need(std::abs(x)<100000&&(i<3||x>=output[i-3]),"ZL assembly page bounds");
    output[i]=float(x);
   }
  }
  need(!additions.empty(),"ZL assembly is empty");
  auto merged=baseCollision;
  unsigned contacts=0;
  if(store->bundle().find(60,"collision")){
   const auto extra=store->find(60,"collision");
   auto bytes=store->read(extra);
   Record record;record.kind=extra.kind;record.source=extra.key;record.meta=extra.meta;
   record.count=extra.count;record.stride=extra.stride;
   wmc(record,bytes);contacts=unsigned(record.count);
   merged=w2collision::combine(baseCollision,bytes);
  }
  const auto count=additions.size();
  zlAssemblyMaterialSha=sha(bank);
  zlAssemblyMaterials=std::move(bank);
  zlOwnedAssemblyStore=std::move(store);
  zlAssemblyStore=zlOwnedAssemblyStore.get();
  sections.merge(additions);
  baseCollision=std::move(merged);
#ifdef ZL_W2C_BAYVIEW
  if(bayview){
   bayviewSafehouse=safehouse;
   bayviewForward=forward;
   Log("BAYVIEW_ADDON_MOUNTED sections=%u collision=%u safehouse=%.2f,%.2f,%.2f",
       unsigned(count),contacts,(*safehouse)[0],(*safehouse)[1],(*safehouse)[2]);
  }
#endif
  Log("ZL_ASSEMBLY_MOUNTED build=%s sections=%u collision=%u",build.c_str(),unsigned(count),contacts);
 }catch(const std::exception& ex){Log("ZL_ASSEMBLY_REFUSED reason=%s",ex.what());}
}

static void InstallZlAssemblyMaterials(){
 if(!zlAssemblyStore)return;
 const auto bank=std::move(zlAssemblyMaterials);
 for(unsigned i=0;i<w2v2disk::r32(bank,12);++i){
  const auto offset=128+std::size_t(i)*88;
  const auto id=w2v2disk::r32(bank,offset);
  Material material;
  EnvironmentMaterial environment;
  memcpy(&material,bank.data()+offset+4,16);
  memcpy(&environment,bank.data()+offset+20,64);
  materials.emplace(id,material);
  envMaterials.emplace(id,environment);
 }
 std::size_t at=128+std::size_t(w2v2disk::r32(bank,12))*88;
 for(unsigned i=0;i<w2v2disk::r32(bank,16);++i){
  EnvironmentAnimation animation{w2v2disk::r32(bank,at),w2v2disk::r32(bank,at+4),{}};
  const unsigned count=w2v2disk::r32(bank,at+8),index=unsigned(envAnimations.size());
  at+=12;
  for(unsigned j=0;j<count;++j,at+=4){
   const unsigned id=w2v2disk::r32(bank,at);
   animation.frames.push_back(id);
   envFrames.emplace(id,std::make_pair(index,j));
  }
  envAnimations.push_back(std::move(animation));
 }
}
