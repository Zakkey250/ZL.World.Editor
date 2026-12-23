#pragma once

static std::map<unsigned, std::set<unsigned>> worldUnitedHiddenDraws;

static bool WorldUnitedDrawVisible(unsigned section, unsigned ordinal) {
 const auto hidden=worldUnitedHiddenDraws.find(section);
 return hidden==worldUnitedHiddenDraws.end()||!hidden->second.count(ordinal);
}

static w2v2disk::B OpenWorldUnitedStadiumEntrance(const w2v2disk::B& bank, const std::string& generation) {
 using namespace w2v2disk;
 // Exact vertices of the two W2C faces and four United faces across the
 // driveable entrance from road node 4038 to 7593 in the verified trial.
 constexpr float a[3]={-3688.61011f,31.08f,3424.01001f};
 constexpr float b[3]={-3694.03003f,31.08f,3435.02002f};
 constexpr float c[3]={-3694.03003f,95.07f,3435.02002f};
 constexpr float d[3]={-3688.61011f,95.07f,3424.01001f};
 constexpr float e[3]={-3686.93188f,31.5711403f,3420.39941f};
 constexpr float f[3]={-3690.484375f,31.5711403f,3427.70996f};
 constexpr float g[3]={-3690.484375f,42.0711403f,3427.70996f};
 constexpr float h[3]={-3686.93188f,42.0711403f,3420.39941f};
 constexpr float i[3]={-3690.484375f,31.5705032f,3427.70996f};
 constexpr float j[3]={-3694.03687f,31.5705032f,3435.02148f};
 constexpr float k[3]={-3694.03687f,42.0705032f,3435.02148f};
 constexpr float l[3]={-3690.484375f,42.0705032f,3427.70996f};
 const float* const walls[][3]={{a,c,d},{a,b,c},{e,f,g},{e,g,h},{i,j,k},{i,k,l}};
 const auto count=r32(bank,8);
 const size_t start=20+80ull*r32(bank,16)+32ull*r32(bank,12);
 J removed=J::array();
 for(const auto& wall:walls){
  unsigned match=count;
  for(unsigned id=0;id<count;++id){
   const auto offset=start+sizeof(w2collision::Face)*id;
   const auto* vertices=bank.data()+offset;
   if(memcmp(vertices,wall[0],12)||memcmp(vertices+12,wall[1],12)||
      memcmp(vertices+24,wall[2],12)||r32(bank,offset+40)!=1)continue;
   need(match==count,"Duplicate United stadium entrance face");
   match=id;
  }
  need(match!=count,"Missing United stadium entrance face");
  removed.push_back(match);
 }
 const J patch={{"schema",1},{"generation",generation},{"collisionSha256",sha(bank)},
                {"removeWalls",removed},{"addFloor",J::array()},{"keepWallFragments",J::array()}};
 return w2collision::apply(bank,patch,generation);
}

// Local trial mount. The authored road master, collisions and geometry must
// belong to the same base generation before any of them can be activated.
static void LoadWorldUnitedTrial(w2v2disk::B& baseCollision) {
 using namespace w2v2disk;
 const auto folder=std::filesystem::path(root)/"W2CMWPublic"/"AddOns"/"WorldUnited";
 if(!std::filesystem::exists(folder/"mount.json"))return;
 File descriptor(folder/"mount.json");
 auto mount=parse(descriptor.read(0,descriptor.size,8192),8192);
 std::string farScenerySha;
 if(mount.contains("farScenerySha256")){
  farScenerySha=str(mount.at("farScenerySha256"),64);
  need(IsPublicDigest(farScenerySha),"United far scenery fingerprint");
  mount.erase("farScenerySha256");
 }
 keys(mount,{"schema","baseBuildId","cityBuildId","buildId","indexSha256","collisionSha256","roadMasterSha256","mapSha256"});
 need(uintv(mount.at("schema"))==1&&mount.at("baseBuildId")==v2Store.buildId&&
      mount.at("cityBuildId")==(triCityBayStore?triCityBayStore->buildId:std::string()),"United base world identity");
 const auto index=str(mount.at("indexSha256"),64);
 const auto build=str(mount.at("buildId"),64);
 const auto road=str(mount.at("roadMasterSha256"),64);
 const auto collisionSha=str(mount.at("collisionSha256"),64);
 const auto mapSha=str(mount.at("mapSha256"),64);
 need(IsPublicDigest(index)&&IsPublicDigest(build)&&IsPublicDigest(road)&&IsPublicDigest(collisionSha)
      &&IsPublicDigest(mapSha),
      "United mount fingerprints");
 File master(std::filesystem::path(root)/"TRACKS"/"L2RA.BUN");
 need(master.size<=16*MiB&&master.fullHash()==road,"United road master fingerprint");
 auto store=std::make_unique<w2source::SourceStore>();
 store->open(folder/"World",index,true);
 need(store->buildId==build&&v2Store.indexBytes+store->indexBytes+
      (triCityBayStore?triCityBayStore->indexBytes:0)<=128*MiB,"United generation or index budget");
 const auto definition=parse(store->read(store->find(1,"world-definition")),65536);
 need(definition.at("runtime")=="WorldUnited"&&definition.at("world")=="L5RA"&&
      definition.at("baseBuildId")==v2Store.buildId&&uintv(definition.at("sectionOffset"))==28000,
      "United world definition");
 auto materials=store->read(store->find(11,"effective-materials"));
 auto states=readEffectiveMaterials(materials).at("materials");
 auto baseStates=readEffectiveMaterials(v2CachedMaterials).at("materials");
 for(auto member=states.begin();member!=states.end();++member){
  const auto id=static_cast<unsigned>(std::stoul(member.key()));
  if(!store->texture(id))continue;
  need(id&&!baseStates.contains(member.key())&&!v2Store.texture(id)&&
       (!triCityBayStore||!triCityBayStore->texture(id)),"United material identity collides with an existing world");
 }
 std::map<unsigned,Section> additions;
 for(const auto& [id,_]:store->pages()){
  need(id>=28000&&id<32000&&!sections.count(id),"United section identity");
  const auto& entry=store->page(id);
  Header header{};
  header.magic=Magic;header.version=Version;header.section=id;
  header.meshes=unsigned(uintv(entry.meta.at("sourceMeshCount")));
  header.vertices=unsigned(uintv(entry.meta.at("sourceVertexCount")));
  header.indices=unsigned(uintv(entry.meta.at("sourceIndexCount")));
  const auto& bounds=entry.meta.at("bounds");
  need(bounds.is_array()&&bounds.size()==6,"United section bounds");
  auto values=&header.minimum.x;
  for(unsigned i=0;i<6;++i){
   const auto value=number(bounds.at(i));
   need(std::abs(value)<100000,"United section coordinate");
   values[i]=float(value);
  }
  for(unsigned i=0;i<3;++i)need(values[i]<=values[i+3],"United section bounds order");
  additions[id].header=header;
 }
 std::map<unsigned, std::set<unsigned>> hiddenDraws;
 if(!farScenerySha.empty()){
  File farScenery(folder/"far-scenery.json");
  const auto bytes=farScenery.read(0,farScenery.size,256*1024);
  need(sha(bytes)==farScenerySha,"United far scenery identity");
  const auto policy=parse(bytes,256*1024);
  keys(policy,{"schema","indexSha256","sections"});
  need(uintv(policy.at("schema"))==1&&policy.at("indexSha256")==index,"United far scenery generation");
  const auto& entries=policy.at("sections");
  need(entries.is_array()&&entries.size()<=additions.size(),"United far scenery section count");
  for(const auto& row:entries){
   need(row.is_array()&&row.size()==2,"United far scenery section");
   const auto id=unsigned(uintv(row[0],31999));
   auto [found,unique]=hiddenDraws.try_emplace(id);
   need(unique&&additions.count(id),"United far scenery section identity");
   const auto maximum=additions.at(id).header.meshes;
   need(maximum&&row[1].is_array()&&!row[1].empty()&&row[1].size()<=maximum,"United far scenery draw count");
   for(const auto& value:row[1])
    need(found->second.insert(unsigned(uintv(value,maximum-1))).second,"Duplicate United far scenery draw");
  }
 }
 File file(folder/"collision.wmc");
 auto extra=file.read(0,file.size,32*MiB);
 need(sha(extra)==collisionSha,"United collision fingerprint");
 Record record;
 record.count=r32(extra,8);
 record.stride=44;
 record.meta={{"triangleCount",record.count},{"nodeCount",r32(extra,12)},{"surfaceCount",r32(extra,16)}};
 wmc(record,extra);
 auto combined=OpenWorldUnitedStadiumEntrance(w2collision::combine(baseCollision,extra),v2Store.buildId);
 File map(folder/"map-textures.bin");
 need(map.size==v2Store.find(61,"native/original-map-textures").bytes&&map.fullHash()==mapSha,
      "United world map or radar fingerprint");
 const auto count=additions.size();
 worldUnitedMaterialSha=sha(materials);
 worldUnitedMapSha=mapSha;
 worldUnitedHiddenDraws=std::move(hiddenDraws);
 worldUnitedMaterials=std::move(materials);
 worldUnitedStore=std::move(store);
 sections.merge(additions);
 baseCollision=std::move(combined);
 if(worldLogEnabled)Log("WORLD_UNITED_MOUNT build=%s pages=%u collision_triangles=%u",
                        build.c_str(),unsigned(count),record.count);
}

static void InstallWorldUnitedMaterials() {
 const auto bank=std::move(worldUnitedMaterials);
 if(!worldUnitedStore)return;
 const auto count=w2v2disk::r32(bank,12);
 for(unsigned i=0;i<count;++i){
  const auto offset=128+std::size_t(i)*88;
  const auto id=w2v2disk::r32(bank,offset);
  if(!worldUnitedStore->texture(id))continue;
  Material material;
  EnvironmentMaterial environment;
  memcpy(&material,bank.data()+offset+4,16);
  memcpy(&environment,bank.data()+offset+20,64);
  materials.emplace(id,material);
  envMaterials.emplace(id,environment);
 }
}

// World United's island has no original land connection. A parked player
// can travel there and return to the same position within their session.
static void HandleWorldUnitedIslandAccess(bool driving) {
 using namespace NFSPluginSDK::MW05;
 if(!worldUnitedStore)return;
 static bool held=true;
 static IRigidBody* savedBody=nullptr;
 static UMath::Vector3 savedPosition{};
 static UMath::Matrix4 savedHeading{};
 DWORD foreground=0;
 GetWindowThreadProcessId(GetForegroundWindow(),&foreground);
 if(foreground!=GetCurrentProcessId()){held=true;return;}
 const bool key=(GetAsyncKeyState(VK_CONTROL)&0x8000)&&
                (GetAsyncKeyState(VK_SHIFT)&0x8000)&&
                (GetAsyncKeyState(VK_F9)&0x8000);
 const bool pressed=key&&!held;
 held=key;
 if(!pressed)return;
 const auto refused=[](const char* reason){
  if(worldLogEnabled)Log("WORLD_UNITED_ISLAND_ACCESS_REFUSED reason=%s",reason);
 };
 if(!driving||!palmont_facility::Roaming()){refused("requires free roam");return;}
 auto body=tri_city_region::playerBody();
 if(!body){refused("no local player");return;}
 const auto velocity=reinterpret_cast<const float*>(&body->GetLinearVelocity());
 if(!std::isfinite(velocity[0])||!std::isfinite(velocity[2])||
    std::hypot(velocity[0],velocity[2])>1.5f){refused("vehicle is moving");return;}
 auto orient=(*reinterpret_cast<void***>(body))[28];
 if(orient!=reinterpret_cast<void*>(0x696D90)){refused("vehicle orientation binding");return;}
 const auto* here=reinterpret_cast<const float*>(&body->GetPosition());
 const bool onIsland=here[2]>=-5440.f&&here[2]<=-3880.f&&here[0]>=-425.f&&here[0]<=1000.f;
 const bool returning=onIsland&&savedBody==body;
 if(onIsland&&!returning){refused("return position is unavailable");return;}
 UMath::Vector3 target{},zero{};
 UMath::Matrix4 heading{};
 if(returning){target=savedPosition;heading=savedHeading;}
 else{
  auto xyz=reinterpret_cast<float*>(&target);
  // The verified start point sits between triangles at the front of the
  // route. Place the player a few metres farther onto continuous paving.
  xyz[0]=109.483407f;xyz[1]=21.414510f;xyz[2]=-4191.750637f;
  auto m=reinterpret_cast<float*>(&heading);
  m[0]=.999078f;m[2]=.042934f;m[5]=1.f;m[8]=-.042934f;m[10]=.999078f;m[15]=1.f;
 }
 const auto* xyz=reinterpret_cast<const float*>(&target);
 RayHit floor;
 if(!collision.Ray({xyz[0],xyz[1]+1.f,xyz[2]},
                   {xyz[0],xyz[1]-2.f,xyz[2]},floor,true)){refused("target floor probe failed");return;}
 if(returning)savedBody=nullptr;
 else{
  savedPosition=body->GetPosition();
  body->GetMatrix4(savedHeading);
  savedBody=body;
 }
 body->SetPosition(target);
 reinterpret_cast<void(__thiscall*)(IRigidBody*,const UMath::Matrix4&)>(orient)(body,heading);
 body->SetLinearVelocity(zero);
 body->SetAngularVelocity(zero);
 if(worldLogEnabled)Log("WORLD_UNITED_ISLAND_ACCESS return=%u target=%.2f,%.2f,%.2f",
                         unsigned(returning),xyz[0],xyz[1],xyz[2]);
}
