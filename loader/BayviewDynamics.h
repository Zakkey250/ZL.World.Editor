#pragma once
struct BayviewBackdropInstance {unsigned model;D3DMATRIX world;};
struct BayviewBackdropZone {
 std::vector<std::array<float,2>> ring;
 std::vector<unsigned> instances;
 float minX=FLT_MAX,minY=FLT_MAX,maxX=-FLT_MAX,maxY=-FLT_MAX;
 bool contains(Vec3 eye)const{
  if(eye.x<minX||eye.x>maxX||eye.y<minY||eye.y>maxY)return false;
  bool inside=false;
  for(size_t i=0,j=ring.size()-1;i<ring.size();j=i++){
   const auto& a=ring[i];const auto& b=ring[j];
   if((a[1]>eye.y)!=(b[1]>eye.y)&&eye.x<(b[0]-a[0])*(eye.y-a[1])/(b[1]-a[1])+a[0])inside=!inside;
  }
  return inside;
 }
};
static std::vector<BayviewBackdropInstance> bayviewBackdrop;
static std::vector<BayviewBackdropZone> bayviewBackdropZones;

// Bayview skins share the loader's regular native rigid bodies and motion renderer.
static void AppendBayviewDynamics(std::map<unsigned,EnvironmentModel>& existing,
                                  std::vector<EnvironmentMotion>& existingMotions) {
 if(!zlAssemblyStore)return;
 using namespace w2v2disk;
 const auto& bundle=zlAssemblyStore->bundle();
 const auto* bank=bundle.find(51,"environment/bayview-models");
 if(!bank)return;
 w2source::Cursor input(bundle.read(*bank));
 need(input.get<unsigned>()==1,"Bayview model format");
 const unsigned count=input.get<unsigned>();
 need(count<=2048,"Bayview model count");
 std::map<unsigned,EnvironmentModel> models;
 for(unsigned i=0;i<count;++i){
  unsigned id=input.get<unsigned>(),parts=input.get<unsigned>();
  need(id&&parts&&parts<=4096&&!existing.count(id)&&!models.count(id),"Bayview model identity");
  auto& cpu=models[id].cpu;
  auto& h=cpu.header;
  h.magic=Magic;h.version=Version;h.section=id;
  const Vec3 low{FLT_MAX,FLT_MAX,FLT_MAX},high{-FLT_MAX,-FLT_MAX,-FLT_MAX};
  h.minimum=low;h.maximum=high;
  for(unsigned j=0;j<parts;++j){
   Mesh mesh{};mesh.texture=input.get<unsigned>();mesh.vertexCount=input.get<unsigned>();mesh.indexCount=input.get<unsigned>();
   need(mesh.vertexCount&&mesh.indexCount&&mesh.indexCount%3==0&&
        cpu.vertices.size()+U(mesh.vertexCount)<=1000000&&cpu.indices.size()+U(mesh.indexCount)<=3000000&&
        U(mesh.vertexCount)*40+U(mesh.indexCount)*4<=input.remaining(),"Bayview mesh extent");
   mesh.firstVertex=unsigned(cpu.vertices.size());mesh.firstIndex=unsigned(cpu.indices.size());mesh.minimum=low;mesh.maximum=high;
   for(unsigned v=0;v<mesh.vertexCount;++v){
    auto vertex=input.get<EnvironmentVertex>();
    const auto p=vertex.position;
    need(std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z)&&std::isfinite(vertex.u)&&std::isfinite(vertex.v),"Bayview vertex");
    mesh.minimum={std::min(mesh.minimum.x,p.x),std::min(mesh.minimum.y,p.y),std::min(mesh.minimum.z,p.z)};
    mesh.maximum={std::max(mesh.maximum.x,p.x),std::max(mesh.maximum.y,p.y),std::max(mesh.maximum.z,p.z)};
    cpu.gpuVertices.push_back(vertex);cpu.vertices.push_back({p,vertex.color,vertex.u,vertex.v});
    cpu.normals.push_back({vertex.normal,vertex.color});
   }
   h.minimum={std::min(h.minimum.x,mesh.minimum.x),std::min(h.minimum.y,mesh.minimum.y),std::min(h.minimum.z,mesh.minimum.z)};
   h.maximum={std::max(h.maximum.x,mesh.maximum.x),std::max(h.maximum.y,mesh.maximum.y),std::max(h.maximum.z,mesh.maximum.z)};
   for(unsigned k=0;k<mesh.indexCount;++k){const auto ix=input.get<unsigned>();need(ix<mesh.vertexCount,"Bayview mesh index");cpu.indices.push_back(ix);}
   cpu.meshes.push_back(mesh);
  }
  h.vertices=unsigned(cpu.vertices.size());h.indices=unsigned(cpu.indices.size());h.meshes=parts;
  PrepareShadowIndices(cpu);PrepareMeshDrawLists(cpu);
 }
 input.end();
 w2source::Cursor poses(zlAssemblyStore->read(zlAssemblyStore->find(51,"environment/bayview-motions")));
 need(poses.get<unsigned>()==1,"Bayview motion format");
 const unsigned entries=poses.get<unsigned>();need(entries<=4096,"Bayview motion count");
 std::vector<EnvironmentMotion> motions;
 for(unsigned i=0;i<entries;++i){
  EnvironmentMotion m;m.model=poses.get<unsigned>();m.count=poses.get<unsigned>();m.section=26000;m.uc=true;
  need(models.count(m.model)&&m.count&&m.count<=100000&&U(m.count)*64<=poses.remaining(),"Bayview motion frames");
  m.bits=0x80000000u|m.count;m.frames.resize(m.count);poses.read(m.frames.data(),size_t(m.count)*64);
  for(const auto& frame:m.frames)for(const auto& row:frame.m)for(float value:row)need(std::isfinite(value),"Bayview motion transform");
  m.initial=m.current=m.frames[0];motions.push_back(std::move(m));
 }
 poses.end();
 if(const auto* scenery=bundle.find(51,"environment/bayview-panorama")){
  w2source::Cursor data(bundle.read(*scenery));
  need(data.get<unsigned>()==1,"Bayview panorama format");
  unsigned n=data.get<unsigned>(),z=data.get<unsigned>();
  need(n&&n<=2048&&z&&z<=2048,"Bayview panorama counts");
  std::vector<BayviewBackdropInstance> instances(n);
  for(auto& instance:instances){
   instance.model=data.get<unsigned>();instance.world=data.get<D3DMATRIX>();
   need(models.count(instance.model),"Bayview panorama model");
   for(const auto& row:instance.world.m)for(float v:row)need(std::isfinite(v),"Bayview panorama placement");
  }
  std::vector<BayviewBackdropZone> zones(z);
  for(auto& zone:zones){
   data.get<unsigned>(); // UG2 boundary id
   const unsigned points=data.get<unsigned>(),ids=data.get<unsigned>();
   need(points>=3&&points<=256&&ids&&ids<=n,"Bayview panorama zone extent");
   zone.ring.resize(points);zone.instances.resize(ids);
   for(auto& xy:zone.ring){
    xy=data.get<std::array<float,2>>();
    need(std::isfinite(xy[0])&&std::isfinite(xy[1]),"Bayview panorama outline");
    zone.minX=std::min(zone.minX,xy[0]);zone.minY=std::min(zone.minY,xy[1]);
    zone.maxX=std::max(zone.maxX,xy[0]);zone.maxY=std::max(zone.maxY,xy[1]);
   }
   for(auto& id:zone.instances){id=data.get<unsigned>();need(id<n,"Bayview panorama zone model");}
  }
  data.end();bayviewBackdrop=std::move(instances);bayviewBackdropZones=std::move(zones);
  Log("BAYVIEW_PANORAMA_LOADED instances=%u zones=%u",n,z);
 }
 existing.merge(models);
 for(auto& m:motions)existingMotions.push_back(std::move(m));
 Log("BAYVIEW_SCENERY_MODELS models=%u moving_parts=%u",count,entries);
}
