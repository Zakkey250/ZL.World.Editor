#pragma once
#include "KantoSurface.generated.h"
#include "KantoSurfaceVisibility.generated.h"
#include "KantoStock.generated.h"
#include "KantoStockVisibility.generated.h"

// Flags and the unanimated step field match kanto_materials.py. Never treat
// the animation step of a legacy material as a texture key.
static constexpr unsigned kantoRoad = 0x08000000u;
static constexpr unsigned kantoWater = 0x04000000u;
static constexpr unsigned kantoLookdev = 0x02000000u;
static constexpr unsigned kantoPackedRoughness = 0x01000000u;
static bool kantoWorld = false, kantoStock = false, kantoNight = false;
static bool kantoDx12TextureBudget = false;
static std::set<unsigned> kantoDetailTextures;

static void SelectKantoWorld() {
 if(!stockReplacement)return;
 unsigned count=0,normals=0,lights=0;
 for(const auto& [id,state]:materials){
  if(!(state.flags&kantoMaterial))continue;
  const auto& m=envMaterials.at(id);
  w2v2disk::need(!m.scroll&&(!m.step||v2Store.texture(unsigned(m.step)))&&
                 (!m.mask||v2Store.texture(m.mask)),"KANTO material dependency");
  if(m.step)kantoDetailTextures.insert(unsigned(m.step));
  if(m.mask)kantoDetailTextures.insert(m.mask);
  ++count; normals+=m.step!=0; lights+=m.mask!=0;
 }
 if(!count)return;
 const auto ini=std::string(root)+"ZL.World.Loader\\runtime.ini";
 kantoWorld=GetPrivateProfileIntA("Kanto","Shaders",1,ini.c_str())!=0;
 kantoNight=GetPrivateProfileIntA("Kanto","Night",0,ini.c_str())!=0;
 kantoDx12TextureBudget=GetPrivateProfileIntA("Kanto","Dx12TextureBudget",0,ini.c_str())!=0;
 Log("KANTO_MATERIALS authored=%u normals=%u emissive=%u shaders=%u",count,normals,lights,unsigned(kantoWorld));
}

static unsigned KantoTextureLimit(unsigned key){
 if(!kantoDx12TextureBudget||!UsesDx12Transport())return 0;
 if(kantoDetailTextures.count(key))return 512;
 const auto row=materials.find(key);
 return row!=materials.end()&&(row->second.flags&kantoMaterial)?1024:0;
}

static const BYTE* KantoShaderBytes(bool faded, const BYTE* original) {
 if(!kantoWorld)return original;
 if(kantoStock)return faded?KantoStockVisibilityCode:KantoStockCode;
 return faded?KantoSurfaceVisibilityCode:KantoSurfaceCode;
}

static bool ReadKantoStockLight() {
 envTOD=kantoNight?.84f:.5f;
 return true;
}

static void BeginKantoSurface() {
 // s7 resides in the same captured D3D9 state block as the other samplers.
 // Normal-map components are linear data, including on an sRGB scene.
 device->SetSamplerState(7,D3DSAMP_SRGBTEXTURE,FALSE);
 device->SetSamplerState(7,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
 device->SetSamplerState(7,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
 device->SetSamplerState(7,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
 device->SetSamplerState(7,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
 device->SetSamplerState(7,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);
 device->SetSamplerState(7,D3DSAMP_MIPMAPLODBIAS,0);
 device->SetSamplerState(7,D3DSAMP_MAXMIPLEVEL,0);
 device->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,FALSE);
 device->SetSamplerState(1,D3DSAMP_SRGBTEXTURE,FALSE);
}

static void BindKantoSurface(const Material& state,const EnvironmentMaterial& m) {
 // The standard Texture() queue retries on subsequent frames. A delayed
 // normal must never stall the whole page or inherit the preceding draw.
 const bool authored=(state.flags&kantoMaterial)!=0;
 auto* normal=authored&&m.step?Texture(unsigned(m.step)):nullptr;
 const bool bound=SUCCEEDED(device->SetTexture(7,normal))&&normal;
 const float mode[4]{bound?1.f:0.f,authored&&(state.flags&kantoWater)?1.f:0.f,
                     kantoStock?(kantoNight?2.f:1.f):0.f,authored&&(state.flags&kantoRoad)?1.f:0.f};
 device->SetPixelShaderConstantF(98,mode,1);
 const float traits[4]{authored&&(state.flags&kantoPackedRoughness)?1.f:0.f,
                      authored&&(state.flags&kantoLookdev)?1.f:0.f,0.f,0.f};
 device->SetPixelShaderConstantF(99,traits,1);
 static bool logged=false;
 if(bound&&!logged){
  Log("KANTO_NORMAL_ACTIVE texture=%08X channels=AG sampler=7",unsigned(m.step));logged=true;
 }
}
