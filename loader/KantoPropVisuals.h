#pragma once

struct KantoFixtureDraw {
 unsigned id;
 EnvironmentModel* model;
 D3DMATRIX transform;
};
static TexturePins kantoFixturePins;
static std::map<unsigned,std::vector<unsigned>> kantoFixtureTextures;
static std::vector<KantoFixtureDraw> kantoFixtureDraws;
static std::map<unsigned,D3DMATRIX> kantoSettledDraws;
static std::map<unsigned,D3DMATRIX> kantoResumedSkins;

static void RememberKantoFixture(NativeProp& p,bool retiring){
 if(!WorldFixture(p)||!p.initialized||!p.nativeTouched)return;
 const auto skin=ucPropVisuals.find(p.id);
 if(skin==ucPropVisuals.end())return;
 D3DMATRIX current{};
 if(p.sim&&SimMatrix(p.sim,current))p.last=current;
 const auto start=kantoResumedSkins.find(p.id);
 const auto pose=SourcePropPose(start==kantoResumedSkins.end()?skin->second.transform:start->second,p.initial,p.last);
 for(const auto& row:pose.m)for(float v:row)if(!std::isfinite(v))return;
 kantoSettledDraws[p.id]=pose;
 if(retiring){
  std::array<float,7> placement{};
  if(KantoBodyPlacement(p.last,placement)){
   ReindexKantoPlacement(p,placement);
   kantoResumedSkins[p.id]=pose;
   Log("KANTO_FIXTURE_SETTLED id=%u at=%.3f,%.3f,%.3f",p.id,p.last._41,p.last._42,p.last._43);
  }
 }
}

static void CutBakedFixture(unsigned id){
 const unsigned ordinal=id-kantoFixtureFirst;
 for(unsigned at=kantoFixtureOffsets[ordinal];at<kantoFixtureOffsets[ordinal+1];++at){
  const auto& range=kantoFixtureRanges[at];
  auto& page=kantoFixtureCuts[range.page];
  page.draws[range.draw].emplace_back(range.first,range.first+range.count);
  if(range.shadow!=~0u)page.shadow.emplace_back(range.shadow,range.shadow+range.count);
 }
}

// Freeze the list, pose and diffuse residency on the scene update. Colour,
// depth and reflection passes use the same snapshot. The visible skin has a
// rest pose even while its nearby native collision spawner is being streamed.
static void SnapshotKantoFixtureVisuals(){
 if(!stockKantoProps||!envMotionsReady)return;
 if(kantoFixtureTextures.empty()&&!ucPropVisuals.empty()){
  std::set<unsigned> keys;
  for(const auto& [id,skin]:ucPropVisuals){
   const auto skinKey=stockKantoWorldFixtures?skin.model:id;
   if(kantoFixtureTextures.count(skinKey))continue;
   auto model=envModels.find(skin.model);
   if(model==envModels.end())continue;
   auto& textures=kantoFixtureTextures[skinKey];
   auto include=[&](unsigned key){
    if(key&&std::find(textures.begin(),textures.end(),key)==textures.end()){
     textures.push_back(key);keys.insert(key);
    }
   };
   for(const auto& mesh:model->second.cpu.meshes){
    include(mesh.texture);
    const auto material=envMaterials.find(mesh.texture);
    if(material!=envMaterials.end()&&(MaterialOf(mesh.texture).flags&kantoMaterial)){
     include(unsigned(material->second.step));
     include(material->second.mask);
    }
   }
  }
  kantoFixturePins.acquire(std::vector<unsigned>(keys.begin(),keys.end()));
 }
 kantoFixtureDraws.clear();
 kantoFixtureCuts.clear();
 const auto snapshot=[&](unsigned id,const D3DMATRIX* motion){
  const auto skin=ucPropVisuals.find(id);
  if(skin==ucPropVisuals.end())return;
  const auto model=envModels.find(skin->second.model);
  const auto textures=kantoFixtureTextures.find(stockKantoWorldFixtures?skin->second.model:id);
  if(model==envModels.end()||textures==kantoFixtureTextures.end())return;
  const auto& matrix=motion?*motion:skin->second.transform;
  const auto& rest=skin->second.transform;
  const float dx=matrix._41-cameraPosition.x,dy=matrix._42-cameraPosition.y;
  const float rx=rest._41-cameraPosition.x,ry=rest._42-cameraPosition.y;
  if(dx*dx+dy*dy>420.f*420.f&&(!stockKantoWorldFixtures||rx*rx+ry*ry>700.f*700.f))return;
  for(unsigned key:textures->second)if(!Texture(key))return;
  auto& mesh=model->second;
  if(!mesh.gpu.vb&&(!sceneUploadBudget.Available(Clock())||!Upload(mesh.cpu,mesh.gpu)))return;
  kantoFixtureDraws.push_back({id,&mesh,matrix});
  if(stockKantoWorldFixtures)CutBakedFixture(id);
 };
 if(stockKantoWorldFixtures){
  for(auto* p:activeProps){
   if(!p->initialized||!p->nativeTouched||!WorldFixture(*p))continue;
   RememberKantoFixture(*p,false);
  }
  for(const auto& [id,matrix]:kantoSettledDraws)snapshot(id,&matrix);
  for(auto& [id, page]:kantoFixtureCuts){
   for(auto& [draw,ranges]:page.draws)std::sort(ranges.begin(),ranges.end());
   std::sort(page.shadow.begin(),page.shadow.end());
  }
  return;
 }
 for(const auto& p:nativeProps){
  if(p->initialized&&p->nativeTouched){
   const auto skin=ucPropVisuals.find(p->id);
   if(skin==ucPropVisuals.end())continue;
   if(p->sim){D3DMATRIX current;if(SimMatrix(p->sim,current))p->last=current;}
   const auto pose=SourcePropPose(skin->second.transform,p->initial,p->last);
   snapshot(p->id,&pose);
  }else{
   snapshot(p->id,nullptr);
  }
 }
}

static unsigned DrawKantoFixtureShadows(const RenderFrustum& frustum){
 if(!stockKantoWorldFixtures||kantoFixtureDraws.empty())return 0;
 unsigned count=0;
 device->SetVertexDeclaration(envDecl);
 for(const auto& draw:kantoFixtureDraws){
  const auto& section=draw.model->gpu;
  Vec3 low{},high{};
  TransformRenderBounds(section.header.minimum,section.header.maximum,draw.transform,low,high);
  if(!frustum.Visible(low,high)||!section.vb)continue;
  device->SetVertexShaderConstantF(5,&draw.transform._11,4);
  device->SetStreamSource(0,section.vb,0,sizeof(EnvironmentVertex));
  device->SetIndices(section.ib);
  for(const auto& mesh:section.meshes){
   const auto material=MaterialOf(mesh.texture);
   if((material.blend&&material.usage!=1)||EnvironmentNightOverlayOf(mesh.texture))continue;
   if(mesh.texture&&!Texture(mesh.texture))continue;
   const float alpha[4]{material.usage==1?TerrainAlphaReference(mesh.texture)/255.f:0};
   device->SetPixelShaderConstantF(0,alpha,1);
   ApplyTerrainMaterial(*device,mesh.texture);
   device->SetTexture(0,mesh.texture?Texture(mesh.texture):nullptr);
   device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
   device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,mesh.firstVertex,0,mesh.vertexCount,mesh.firstIndex,mesh.indexCount/3);
   ++count;
  }
 }
 return count;
}

static void DrawKantoFixtureVisuals(const D3DMATRIX& clip,bool shaded,bool mainView){
 if(kantoFixtureDraws.empty())return;
 if(shaded){
  device->SetVertexDeclaration(envDecl);
  device->SetVertexShader(envDepthPass?envDepthVS:envVS);
  device->SetPixelShader(envDepthPass?envDepthPS:envPS);
  device->SetVertexShaderConstantF(0,&clip._11,4);
 }
 const RenderFrustum frustum(clip);
 EnvironmentMeshLights noLights;noLights.day.fill(~0u);noLights.night.fill(~0u);
 static const bool audit=worldLogEnabled&&GetPrivateProfileIntA("Debug","KantoFixtureDraw",0,Path("ZL.World.Loader/runtime.ini").c_str())!=0;
 for(const auto& draw:kantoFixtureDraws){
  unsigned triangles=0;
  DrawEnvironmentModel(*draw.model,draw.transform,frustum,shaded,noLights,audit&&mainView?&triangles:nullptr);
  if(triangles){
   const auto* bytes=reinterpret_cast<const BYTE*>(&draw.transform);
   const auto checksum=w2v2disk::crc(w2v2disk::B(bytes,bytes+sizeof(draw.transform)));
   Log("KANTO_FIXTURE_DRAW frame=%u id=%u depth=%u tris=%u pose=%08X",frameCounter,draw.id,unsigned(envDepthPass),triangles,checksum);
  }
 }
 const auto identity=EnvironmentIdentity();
 if(shaded)device->SetVertexShaderConstantF(5,&identity._11,4);
 else device->SetTransform(D3DTS_WORLD,&identity);
}
