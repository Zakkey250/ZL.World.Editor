#pragma once
#include "CityFixtureProfiles.h"
// Bound to a specific UC world by both the mount digest and the embedded build ID.
struct CityLens {unsigned type,section; Vec3 position,direction;};
static_assert(sizeof(CityLens)==32);
struct CityAppearance {
 std::array<unsigned,2> flashTextures{};
 std::vector<CityLens> lenses;
 std::set<unsigned> opaque;
 bool verifiedFixtureProfiles=false;
};
static CityAppearance cityAppearance;
static std::map<std::pair<int,int>,std::vector<unsigned>> cityReceiverLights;

static CityAppearance ReadCityAppearance(const std::filesystem::path& path,const std::string& digest,
                                        const std::string& build,const w2source::SourceStore& store){
 using namespace w2v2disk;
 File f(path);
 auto bytes=f.read(0,f.size,4*MiB);
 need(bytes.size()>=56&&sha(bytes)==digest&&!memcmp(bytes.data(),"TCBLENS2",8)&&
      hex(bytes.data()+8,32)==build,"UC appearance identity");
 unsigned n=r32(bytes,40), m=r32(bytes,44);
 need(n<=65536&&m<=4096&&56+U(n)*32+U(m)*4==bytes.size(),"UC appearance extent");
 CityAppearance result;
 result.flashTextures={r32(bytes,48),r32(bytes,52)};
 result.lenses.resize(n);
 if(n)memcpy(result.lenses.data(),bytes.data()+56,size_t(n)*32);
 result.verifiedFixtureProfiles=sha(B(bytes.begin()+40,bytes.end()))==cityFixtureProfileSource;
 for(const auto& l:result.lenses){
  const auto& p=l.position;
  auto norm=Dot(l.direction,l.direction);
  need((l.type==12||(l.type>=21&&l.type<=26))&&store.pages().count(l.section)&&
       std::abs(p.x)<100000&&std::abs(p.y)<100000&&std::abs(p.z)<100000&&
       norm>.98f&&norm<1.02f,"UC appearance lens");
 }
 for(unsigned i=0;i<m;++i){
  auto h=r32(bytes,56+n*32+i*4);
  need(store.texture(h)&&result.opaque.insert(h).second,"UC opaque facade identity");
 }
 return result;
}

static void InstallCityLenses(){
 std::multimap<int,Vec3> animatedHeads;
 for(const auto& l:cityAppearance.lenses)
  if(l.type==26)animatedHeads.emplace(int(std::floor(l.position.x)),l.position);
 unsigned streetFixtures=0, workFixtures=0, shelteredFixtures=0;
 const auto* profile=std::begin(cityFixtureRanges);
 const auto* profileEnd=std::end(cityFixtureRanges);
 for(unsigned index=0;index<cityAppearance.lenses.size();++index){
  const auto& lens=cityAppearance.lenses[index];
  const auto& p=lens.position;
  auto type=lens.type==26?24u:lens.type;
  const DWORD tint=type==21||type==25?0xff2020ff:type==22||type==24?0xff18bbff:type==23?0xff55ff28:0;
  envFlares.push_back({p,tint,type,lens.section,lens.direction});
  if(type!=12)continue;
  while(profile!=profileEnd&&profile->last<index)++profile;
  // Keep the calibrated street pool distinct from concentrated work lamps
  // and from the closely spaced luminaires in tunnels and parking structures.
  float range=25.f, intensity=.82f;
  if(cityAppearance.verifiedFixtureProfiles&&profile!=profileEnd&&profile->first<=index){
   if(profile->kind==CityFixtureKind::Street){range=46.f;intensity=2.25f;++streetFixtures;}
   else {range=20.f;intensity=.42f;++workFixtures;}
  }else ++shelteredFixtures;
  const auto id=unsigned(envLights.size());
  envLights.push_back({p,{1.f,.85f,.62f},intensity,range,{0,0,-1},3,.92f,.06f,0});
  // Compiled page tiles use their centre cell. Only the streaming worker
  // consults this grid, once when the page enters memory.
  const float radius=range+32.f;
  for(int x=int(std::floor((p.x-radius)/64));x<=int(std::floor((p.x+radius)/64));++x)
   for(int y=int(std::floor((p.y-radius)/64));y<=int(std::floor((p.y+radius)/64));++y)
    cityReceiverLights[{x,y}].push_back(id);
 }
 // The geometry of a UC flashing head also contains a static three-colour
 // atlas. Only the authored animation should illuminate this housing.
 const auto before=envFlares.size();
 envFlares.erase(std::remove_if(envFlares.begin(),envFlares.end(),[&](const EnvironmentFlare& l){
  if(l.section<32768||l.type<21||l.type>23)return false;
  int cell=int(std::floor(l.position.x));
  for(auto it=animatedHeads.lower_bound(cell-1);it!=animatedHeads.end()&&it->first<=cell+1;++it){
   const auto d=Sub(l.position,it->second);
   if(d.x*d.x+d.y*d.y<.35f*.35f&&std::abs(d.z)<.85f)return true;
  }
  return false;
 }),envFlares.end());
 if(worldLogEnabled){
  Log("UC_SOURCE_OWNED_HEADS heads=%u secondary_lenses_removed=%u",
      unsigned(animatedHeads.size()),unsigned(before-envFlares.size()));
  Log("UC_FIXTURE_LIGHT_PROFILES street=%u work=%u sheltered=%u verified=%u",
      streetFixtures,workFixtures,shelteredFixtures,unsigned(cityAppearance.verifiedFixtureProfiles));
 }
}

static void ApplyCityAppearanceDraws(PageCpu& page){
 if(page.id<32768||!triCityBayStore)return;
 for(auto& d:page.draws){
  auto& slots=d.lights.night;
  const auto& lo=d.minimum;const auto& hi=d.maximum;
  Vec3 mid{(lo.x+hi.x)*.5f,(lo.y+hi.y)*.5f,(lo.z+hi.z)*.5f};
  auto it=cityReceiverLights.find({int(std::floor(mid.x/64)),int(std::floor(mid.y/64))});
  if(it==cityReceiverLights.end())continue;
  std::array<std::pair<float,unsigned>,8> best;
  best.fill({FLT_MAX,~0u});
  auto consider=[&](unsigned id){
   if(id>=envLights.size())return;
   const auto& l=envLights[id];const auto& p=l.position;
   Vec3 gap{std::max({lo.x-p.x,0.f,p.x-hi.x}),std::max({lo.y-p.y,0.f,p.y-hi.y}),std::max({lo.z-p.z,0.f,p.z-hi.z})};
   if(Dot(gap,gap)>l.range*l.range)return;
   auto delta=Sub(p,mid);
   const std::pair<float,unsigned> value{Dot(delta,delta),id};
   if(value>=best.back())return;
   auto pos=std::lower_bound(best.begin(),best.end(),value);
   if(pos->second==id)return;
   std::move_backward(pos,best.end()-1,best.end());*pos=value;
  };
  for(auto id:slots)consider(id);
  for(auto id:it->second)consider(id);
  for(size_t i=0;i<slots.size();++i)slots[i]=best[i].second;
 }
 auto& alpha=page.order[1];
 alpha.erase(std::remove_if(alpha.begin(),alpha.end(),[&](unsigned index){
  auto& d=page.draws[index];
  if(!cityAppearance.opaque.count(d.texture))return false;
  d.pass=0;page.order[0].push_back(index);return true;
 }),alpha.end());
}
