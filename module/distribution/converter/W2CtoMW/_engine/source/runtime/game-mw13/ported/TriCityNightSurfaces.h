#pragma once

// Converted Undercover material IDs. The enclosure and the optical face share
// an atlas on the street and tunnel fixtures.
struct TriCityNightSurface {
 unsigned texture;
 float brightness;
 unsigned columns, rows;
 float left, top, right, bottom;
 bool round;
};

static constexpr TriCityNightSurface cityNightSurfaces[]{
 {0x2FFDFe9Fu,3.1f,0,0,.73f,.80f,.992f,.998f,true}, // OBJ_STREETLIGHTA
 {0x767C29A2u,3.1f,0,0,.73f,.80f,.992f,.998f,true},
 {0x6393D54Fu,2.8f,0,0,.48f,.04f,.75f,.46f,true}, // OBJ_RTSTREETLIGHT
 {0x4AECB63Eu,2.8f,0,0,.48f,.04f,.75f,.46f,true},
 {0x00D6DA67u,2.8f,0,0,.75f,.04f,.99f,.47f,false}, // OBJ_STREETLAMPB
 {0xFB916EFDu,2.8f,0,0,.75f,.02f,.99f,.26f,false}, // OBJ_STREETLAMP
 {0x1F8279E3u,1.25f,0,0,.5f,.5f,1.f,1.f,false}, // OBJ_TUNNELBLIGHT, source _I
 {0x6029AA55u,1.25f,0,0,.5f,.5f,1.f,1.f,false},
 {0xB1395DD8u,2.1f,7,4,.09f,.12f,.90f,.92f,false}, // ARC_HIGHRISEGLASSWINDOWS_01
 {0xA9A8EA14u,2.0f,7,4,.10f,.10f,.91f,.92f,false},
 {0x1B79D5D9u,2.0f,8,5,.13f,.15f,.88f,.86f,false},
 {0xA13DE1B5u,1.9f,13,3,.16f,.16f,.86f,.87f,false},
 {0x3F16FE39u,2.1f,12,4,.14f,.13f,.86f,.85f,false},
 {0x894D224Au,1.8f,4,4,.18f,.20f,.84f,.83f,false}, // ARC_MTLORISEWINDOWS_01
 {0xA36F5E19u,1.9f,8,4,.13f,.22f,.88f,.81f,false},
};

struct TriCityNightTexture {
 const TriCityNightSurface* surface;
 IDirect3DTexture9* gpu=nullptr;
};
static std::map<unsigned,TriCityNightTexture> cityNightTextures;

static void ReleaseTriCityNightMasks(){
 for(auto& entry:cityNightTextures){
  auto& texture=entry.second.gpu;
  if(texture){texture->Release();texture=nullptr;}
 }
}

static void ConfigureTriCityNightSurface(unsigned hash,EnvironmentMaterial& material){
 for(const auto& surface:cityNightSurfaces){
  if(surface.texture!=hash)continue;
  cityNightTextures.emplace(hash,TriCityNightTexture{&surface});
  material.mask=hash;
  material.brightness=surface.brightness;
  material.rgb[0]=1.f;material.rgb[1]=.89f;material.rgb[2]=.74f;
  material.always=material.prelit=material.vertexColor=0;
  return;
 }
 switch(hash){
 case 0x46340FFFu: case 0xB276EAF6u: case 0xF6AF2E03u: case 0x5E6B048Cu: // Lit window faces.
 case 0xE88B4B6Cu: case 0xC36A3A8Eu: case 0xDF54D3C1u: // Authored window glow planes.
  material.brightness=1.3f;
  material.prelit=1;
  material.always=material.vertexColor=0;
  break;
 }
}

static float CityNightCoverage(const TriCityNightSurface& surface,float u,float v){
 if(surface.columns){
  u*=surface.columns;v*=surface.rows;
  const auto col=unsigned(u),row=unsigned(v);
  const auto pattern=(col*13+row*7+col*row*3+surface.texture)%11;
  if(pattern>=4)return 0;
  u-=col;v-=row;
 }
 if(u<surface.left||u>=surface.right||v<surface.top||v>=surface.bottom)return 0;
 if(surface.round){
  const auto x=(u-surface.left)*2/(surface.right-surface.left)-1;
  const auto y=(v-surface.top)*2/(surface.bottom-surface.top)-1;
  if(x*x+y*y>=1)return 0;
 }
 return 1;
}

static IDirect3DTexture9* TriCityNightMask(unsigned hash){
 auto it=cityNightTextures.find(hash);
 if(it==cityNightTextures.end())return nullptr;
 auto& mask=it->second;
 if(mask.gpu)return mask.gpu;
 constexpr unsigned size=128,levels=8;
 IDirect3DTexture9* texture=nullptr;
 if(FAILED(device->CreateTexture(size,size,levels,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr)))return nullptr;
 std::vector<unsigned char> pixels(size*size);
 for(unsigned y=0;y<size;++y)
  for(unsigned x=0;x<size;++x)
   pixels[y*size+x]=CityNightCoverage(*mask.surface,(x+.5f)/size,(y+.5f)/size)>0?255:0;
 for(unsigned level=0,width=size;level<levels;++level,width/=2){
  D3DLOCKED_RECT lock{};
  if(FAILED(texture->LockRect(level,&lock,nullptr,0))){texture->Release();return nullptr;}
  for(unsigned y=0;y<width;++y){
   auto* row=reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits)+y*lock.Pitch);
   for(unsigned x=0;x<width;++x)row[x]=0xFF000000u|pixels[y*width+x]*0x00010101u;
  }
  texture->UnlockRect(level);
  const unsigned next=width/2;
  for(unsigned y=0;y<next;++y)
   for(unsigned x=0;x<next;++x){
    const auto p=2*(y*width+x);
    pixels[y*next+x]=static_cast<unsigned char>((pixels[p]+pixels[p+1]+pixels[p+width]+pixels[p+width+1]+2)/4);
   }
 }
 mask.gpu=texture;
 return texture;
}
