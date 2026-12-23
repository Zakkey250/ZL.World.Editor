#pragma once
#include <NFSPluginSDK/Game.MW05/Types/IPlayer.h>
#include <NFSPluginSDK/Game.MW05/Types/ISimable.h>
#include <NFSPluginSDK/Game.MW05/Types/IRigidBody.h>

#include "TriCitySkyPS.generated.h"
#include "TriCitySkyVS.generated.h"
namespace tri_city_region {
using namespace NFSPluginSDK::MW05;
struct Vertex {float x,y,z,u,v;};
struct Layer {
 std::vector<Vertex> vertices;
 std::vector<unsigned short> indices;
 std::vector<unsigned char> dxt5;
 unsigned width=0,height=0;
 IDirect3DTexture9* texture=nullptr;
 IDirect3DVertexBuffer9* vb=nullptr;
 IDirect3DIndexBuffer9* ib=nullptr;
};
static std::array<Layer,4> layers,overcastLayers;
struct Zone {
 unsigned style;
 float rotation,intensity,sun[3],ambient[3],hemisphere[3],fog[3],nearFog,farFog,fogExponent,farTint[3],longitude,latitude;
};
static_assert(sizeof(Zone)==92);
static std::vector<Zone> zones;
static std::vector<unsigned char> zoneGrid;
static unsigned gridX,gridY;
static float gridOrigin[2],gridSpacing;
struct Lighting {
 float rotationX=0,rotationY=0,overcast=0;
 float diffuse[3]{},ambient[3]{},fog[3]{},farTint[3]{},direction[3]{},nearFog=0,farFog=0;
};
static bool inRegion(Vec3 eye);
static Lighting lighting(Vec3 eye){
 const float gx=std::clamp((eye.x-gridOrigin[0])/gridSpacing,0.f,float(gridX-1));
 const float gy=std::clamp((eye.y-gridOrigin[1])/gridSpacing,0.f,float(gridY-1));
 const unsigned x=unsigned(gx),y=unsigned(gy);
 Lighting result;
 constexpr float radians=3.14159265f/180.f;
 for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx){
  const float w=(dx?gx-x:1-(gx-x))*(dy?gy-y:1-(gy-y));
  const auto& z=zones[zoneGrid[std::min(y+dy,gridY-1)*gridX+std::min(x+dx,gridX-1)]];
  result.rotationX+=w*std::cos(z.rotation*radians);result.rotationY+=w*std::sin(z.rotation*radians);
  result.overcast+=w*(z.style==6);
  const float az=z.latitude*radians,el=z.longitude*radians;
  result.direction[0]+=w*std::cos(el)*std::cos(az);result.direction[1]+=w*std::cos(el)*std::sin(az);result.direction[2]+=w*std::sin(el);
  for(unsigned i=0;i<3;++i){
   result.diffuse[i]+=w*z.sun[i]*z.intensity;
   // UC stores a hemisphere colour alongside the base ambient. MW accepts
   // one ambient term; average the upper and lower hemispheres.
   result.ambient[i]+=w*3.14159265f*(z.ambient[i]+.5f*z.hemisphere[i]);
   result.fog[i]+=w*z.fog[i];result.farTint[i]+=w*z.farTint[i];
  }
  result.nearFog+=w*z.nearFog;result.farFog+=w*z.farFog;
 }
 return result;
}
// MW SunSet Weather.yml evening keys are .635, .71, .73, .77 and .80.
// Both the sky and the world read MW's clock; the UC zone data has no hour.
static float duskWeight(float time){
 if(!std::isfinite(time)||time<=.635f||time>=.8f)return 0.f;
 const float t=std::clamp(std::min((time-.635f)/(.71f-.635f),(.8f-time)/(.8f-.73f)),0.f,1.f);
 return t*t*(3.f-2.f*t);
}
static float skyClock(){
 const auto tod=*reinterpret_cast<const BYTE* const*>(0x9B392C);
 return tod?*reinterpret_cast<const float*>(tod+8):0.f;
}
static float surfaceDusk=0.f;
static Lighting surfaceZone;
static void blendSurface(float* diffuse,float* ambient){
 if(surfaceDusk<=0.f)return;
 for(unsigned i=0;i<3;++i){
  diffuse[i]=std::lerp(diffuse[i],surfaceZone.diffuse[i],surfaceDusk);
  ambient[i]=std::lerp(ambient[i],surfaceZone.ambient[i],surfaceDusk);
 }
}
static void applySunset(Vec3 eye,float time,float* diffuse,float* ambient,float* fog,float* fogSun,float* fogValue){
 surfaceDusk=duskWeight(time);
 if(surfaceDusk<=0.f)return;
 if(!inRegion(eye)){surfaceDusk=0.f;return;}
 surfaceZone=lighting(eye);
 blendSurface(diffuse,ambient);
 for(unsigned i=0;i<3;++i){
  fog[i]=std::lerp(fog[i],surfaceZone.fog[i],surfaceDusk);
  fogSun[i]=std::lerp(fogSun[i],surfaceZone.farTint[i],surfaceDusk);
 }
 const float zoneFog[]={surfaceZone.farFog,1.f/std::max(1.f,surfaceZone.farFog-surfaceZone.nearFog),1.f,1.f};
 for(unsigned i=0;i<4;++i)fogValue[i]=std::lerp(fogValue[i],zoneFog[i],surfaceDusk);
}
static IDirect3DPixelShader9* skyShader=nullptr;
static IDirect3DVertexShader9* skyVertices=nullptr;
static IDirect3DVertexDeclaration9* skyLayout=nullptr;
static constexpr float north=-2750.73054f;
static bool keyHeld=false,hasReturn=false;
static UMath::Vector3 returnPoint{};
static UMath::Matrix4 returnOrientation{};

static IRigidBody* playerBody(){
 auto players=*reinterpret_cast<IPlayer***>(0x92D87C);
 unsigned count=*reinterpret_cast<unsigned*>(0x92D884);
 if(!players||count>8)return nullptr;
 for(unsigned i=0;i<count;++i){
  if(!players[i]||!players[i]->IsLocal())continue;
  auto sim=players[i]->GetSimable();
  return sim?sim->GetRigidBody():nullptr;
 }
 return nullptr;
}
static void warp(bool driving){
 DWORD foreground=0;
 GetWindowThreadProcessId(GetForegroundWindow(),&foreground);
 bool down=(GetAsyncKeyState(VK_DELETE)&0x8000)!=0;
 bool pressed=down&&!keyHeld;
 keyHeld=down;
 if(!driving||!palmont_facility::Roaming()||!pressed||foreground!=GetCurrentProcessId()||!triCityBayStore)return;
 auto body=playerBody();
 if(!body)return;
 UMath::Vector3 target{},zero{};
 auto xyz=reinterpret_cast<float*>(&target);
 UMath::Matrix4 heading{};
 if(hasReturn){target=returnPoint;heading=returnOrientation;hasReturn=false;}
 else {
  returnPoint=body->GetPosition();
  body->GetMatrix4(returnOrientation);
  xyz[0]=2750.73054f;xyz[1]=309.19065f;xyz[2]=2267.32861f;
  auto m=reinterpret_cast<float*>(&heading);
  m[0]=.99823939f;m[2]=-.05931382f;m[5]=1;m[8]=.05931382f;m[10]=.99823939f;m[15]=1;
  hasReturn=true;
 }
 body->SetPosition(target);
 auto setOrientation=(*reinterpret_cast<void***>(body))[28];
 if(setOrientation==reinterpret_cast<void*>(0x696D90))
  reinterpret_cast<void(__thiscall*)(IRigidBody*,const UMath::Matrix4&)>(setOrientation)(body,heading);
 body->SetLinearVelocity(zero);
 body->SetAngularVelocity(zero);
 if(worldLogEnabled)Log("TRICITY_WARP target=%.2f,%.2f,%.2f",xyz[0],xyz[1],xyz[2]);
}
static void loadDome(const std::filesystem::path& path,const char* digest,std::array<Layer,4>& target){
 using namespace w2v2disk;
 File f(path);auto b=f.read(0,f.size,4*MiB);
 need(sha(b)==digest,"UC sky bank");
 size_t p=0;
 for(auto& l:target){
  unsigned nv=r32(b,p),ni=r32(b,p+4);
  l.width=r32(b,p+8);l.height=r32(b,p+12);p+=16;
  size_t bytes=((l.width+3)/4)*((l.height+3)/4)*16;
  need(nv<=1024&&ni<=8192&&p+nv*sizeof(Vertex)+ni*2+bytes<=b.size(),"UC sky extent");
  l.vertices.resize(nv);memcpy(l.vertices.data(),b.data()+p,nv*sizeof(Vertex));p+=nv*sizeof(Vertex);
  l.indices.resize(ni);memcpy(l.indices.data(),b.data()+p,ni*2);p+=ni*2;
  l.dxt5.assign(b.begin()+p,b.begin()+p+bytes);p+=bytes;
 }
 need(p==b.size(),"UC sky bank end");
}
static void loadSky(const std::filesystem::path& directory){
 using namespace w2v2disk;
 loadDome(directory/"sky.bin","ba38f80482b5b76c05b6b77b2c4c1f79477f2d90bc0689908bdcfc7724854c36",layers);
 loadDome(directory/"sky06.bin","a485ab1274f46ae995e4dec323dbc6a52d9d1819d7c9b4d83a29c2e92ccc964e",overcastLayers);
 File f(directory/"sunset.bin");auto b=f.read(0,f.size,128*1024);
 need(sha(b)=="d27a6117def3d5ad8a8ccc1d9fef0d9ecff90fe314bb71591a328a926e841f42"&&b.size()>=32&&!memcmp(b.data(),"UCSUNS01",8),"UC Sunset zones");
 unsigned count=r32(b,8);gridX=r32(b,12);gridY=r32(b,16);
 memcpy(gridOrigin,b.data()+20,8);memcpy(&gridSpacing,b.data()+28,4);
 need(count>0&&count<64&&gridX>0&&gridX<256&&gridY>0&&gridY<256&&gridSpacing>0&&b.size()==32+count*sizeof(Zone)+gridX*gridY,"UC Sunset zone extent");
 zones.resize(count);memcpy(zones.data(),b.data()+32,count*sizeof(Zone));
 zoneGrid.assign(b.begin()+32+count*sizeof(Zone),b.end());
 need(*std::max_element(zoneGrid.begin(),zoneGrid.end())<count,"UC Sunset zone index");
}
static void releaseSky(){
 if(skyShader){skyShader->Release();skyShader=nullptr;}
 if(skyVertices){skyVertices->Release();skyVertices=nullptr;}
 if(skyLayout){skyLayout->Release();skyLayout=nullptr;}
 for(auto* bank:{&layers,&overcastLayers})for(auto& l:*bank)if(l.texture){l.texture->Release();l.texture=nullptr;}
 for(auto& l:layers){
  if(l.vb){l.vb->Release();l.vb=nullptr;}
  if(l.ib){l.ib->Release();l.ib=nullptr;}
 }
}
static bool upload(Layer& l){
 if(l.texture)return true;
 IDirect3DTexture9* texture=nullptr;
 if(FAILED(device->CreateTexture(l.width,l.height,1,D3DUSAGE_DYNAMIC,D3DFMT_DXT5,D3DPOOL_DEFAULT,&texture,nullptr)))return false;
 D3DLOCKED_RECT lock{};
 if(FAILED(texture->LockRect(0,&lock,nullptr,D3DLOCK_DISCARD))){texture->Release();return false;}
 unsigned pitch=(l.width+3)/4*16;
 for(unsigned row=0;row<(l.height+3)/4;++row)
  memcpy(static_cast<BYTE*>(lock.pBits)+row*lock.Pitch,l.dxt5.data()+row*pitch,pitch);
 texture->UnlockRect(0);l.texture=texture;return true;
}
static bool inRegion(Vec3 eye){
 if(!triCityBayStore||eye.y>north+50.f||eye.y<north-9200.f||eye.x< -4650.f||eye.x>6700.f)return false;
 auto body=playerBody();if(!body)return false;
 auto pos=reinterpret_cast<const float*>(&body->GetPosition());
 if(pos[0]<-north-32.f||pos[0]>-north+9000.f||pos[2]<-4650.f||pos[2]>6700.f)return false;
 return true;
}
static bool uploadSkyMesh(Layer& l){
 if(l.vb&&l.ib)return true;
 const UINT vbBytes=UINT(l.vertices.size()*sizeof(Vertex)),ibBytes=UINT(l.indices.size()*sizeof(unsigned short));
 IDirect3DVertexBuffer9* vb=nullptr;
 IDirect3DIndexBuffer9* ib=nullptr;
 void* ptr=nullptr;
 if(FAILED(device->CreateVertexBuffer(vbBytes,D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,&vb,nullptr)))return false;
 bool ok=SUCCEEDED(vb->Lock(0,vbBytes,&ptr,0));
 if(ok){memcpy(ptr,l.vertices.data(),vbBytes);ok=SUCCEEDED(vb->Unlock());}
 if(ok)ok=SUCCEEDED(device->CreateIndexBuffer(ibBytes,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,&ib,nullptr));
 if(ok)ok=SUCCEEDED(ib->Lock(0,ibBytes,&ptr,0));
 if(ok){memcpy(ptr,l.indices.data(),ibBytes);ok=SUCCEEDED(ib->Unlock());}
 if(!ok){if(ib)ib->Release();vb->Release();return false;}
 l.vb=vb;l.ib=ib;return true;
}
static bool drawSky(Vec3 eye,const D3DMATRIX& view,const D3DMATRIX& projection,float weight){
 auto z=lighting(eye);
 for(auto* bank:{&layers,&overcastLayers})for(auto& l:*bank)if(!upload(l))return false;
 for(auto& l:layers)if(!uploadSkyMesh(l))return false;
 if(!skyShader && FAILED(device->CreatePixelShader(reinterpret_cast<const DWORD*>(triCitySkyPS),&skyShader)))return false;
 if(!skyVertices && FAILED(device->CreateVertexShader(reinterpret_cast<const DWORD*>(triCitySkyVS),&skyVertices)))return false;
 const D3DVERTEXELEMENT9 layout[]={{0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
     {0,12,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},D3DDECL_END()};
 if(!skyLayout && FAILED(device->CreateVertexDeclaration(layout,&skyLayout)))return false;
 IDirect3DStateBlock9* state=nullptr;
 if(FAILED(device->CreateStateBlock(D3DSBT_ALL,&state)))return false;
 D3DVIEWPORT9 oldViewport{};device->GetViewport(&oldViewport);
 auto centered=view;centered._41=centered._42=centered._43=0;
 device->SetVertexShader(skyVertices);device->SetPixelShader(skyShader);device->SetVertexDeclaration(skyLayout);
 device->SetVertexShaderConstantF(0,&centered._11,4);
 device->SetVertexShaderConstantF(4,&projection._11,4);
 float parameters[]={z.rotationX,z.rotationY,z.overcast,weight};
 device->SetVertexShaderConstantF(8,parameters,1);device->SetPixelShaderConstantF(0,parameters,1);
 for(unsigned sampler:{0u,1u}){
  device->SetSamplerState(sampler,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);device->SetSamplerState(sampler,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
  device->SetSamplerState(sampler,D3DSAMP_SRGBTEXTURE,FALSE);device->SetSamplerState(sampler,D3DSAMP_MAXMIPLEVEL,0);
  device->SetSamplerState(sampler,D3DSAMP_MIPFILTER,D3DTEXF_NONE);device->SetSamplerState(sampler,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
  device->SetSamplerState(sampler,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
 }
 device->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE);
 device->SetRenderState(D3DRS_STENCILENABLE,FALSE);
 device->SetRenderState(D3DRS_CLIPPLANEENABLE,0);
 device->SetSamplerState(0,D3DSAMP_MAXMIPLEVEL,0);
 device->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
 device->SetRenderState(D3DRS_LIGHTING,FALSE);device->SetRenderState(D3DRS_FOGENABLE,FALSE);
 device->SetRenderState(D3DRS_ZENABLE,TRUE);device->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
 device->SetRenderState(D3DRS_COLORWRITEENABLE,15);
 device->SetRenderState(D3DRS_SRGBWRITEENABLE,FALSE);device->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,FALSE);
 device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
 device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
 device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0);
 device->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
 device->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
 device->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);device->SetRenderState(D3DRS_ALPHABLENDENABLE,weight<1.f);
 device->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);
 device->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
 device->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
 device->SetRenderState(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_RED|D3DCOLORWRITEENABLE_GREEN|D3DCOLORWRITEENABLE_BLUE);
 device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
 device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
 device->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
 device->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
 bool drawn=true;
 for(unsigned i=0;i<layers.size();++i){
  auto& l=layers[i];device->SetTexture(0,l.texture);device->SetTexture(1,overcastLayers[i].texture);
  const bool bound=SUCCEEDED(device->SetStreamSource(0,l.vb,0,sizeof(Vertex)))&&SUCCEEDED(device->SetIndices(l.ib));
  drawn &= bound&&SUCCEEDED(device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,unsigned(l.vertices.size()),0,unsigned(l.indices.size()/3)));
 }
 state->Apply();state->Release();device->SetViewport(&oldViewport);
 return drawn;
}
static void (__cdecl* originalSky)(void*,float,int)=nullptr;
static void __cdecl sky(void* target,float scale,int flags){
 bool drawn=false,baseDrawn=false;
 float weight=0.f,time=0.f;bool region=false;
 if(triCityBayStore&&device&&!v2Lost&&target==reinterpret_cast<void*>(0x919650)&&*reinterpret_cast<int*>(0x925E90)==6){
  auto camera=*reinterpret_cast<D3DMATRIX**>(target);
  if(camera){
   auto& v=camera[0];
   Vec3 eye={-(v._41*v._11+v._42*v._12+v._43*v._13),-(v._41*v._21+v._42*v._22+v._43*v._23),
             -(v._41*v._31+v._42*v._32+v._43*v._33)};
   region=inRegion(eye);
   if(region){
    time=skyClock();weight=duskWeight(time);
    if(weight>0.f){
     const D3DMATRIX view=v,projection=camera[1];
     if(weight<1.f){originalSky(target,scale,flags);baseDrawn=true;}
     drawn=drawSky(eye,view,projection,weight);
    }
   }
  }
 }
 if(!drawn&&!baseDrawn)originalSky(target,scale,flags);
 if(worldLogEnabled&&target==reinterpret_cast<void*>(0x919650)){
  static int previous=-9;
  const int phase=region?int(weight*10.f+.5f):-1;
  if(previous!=phase){previous=phase;Log("TRICITY_SKY region=%d active=%d mw_clock=%.4f uc_sunset_weight=%.3f",int(region),int(drawn),time,weight);}
 }
}
static void installSky(){
 auto fn=reinterpret_cast<void*>(0x6DE210);
 if(MH_CreateHook(fn,sky,reinterpret_cast<void**>(&originalSky))==MH_OK)MH_EnableHook(fn);
}
}
