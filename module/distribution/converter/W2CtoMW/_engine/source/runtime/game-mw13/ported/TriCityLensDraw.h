#pragma once
static bool CityPhaseOn(const EnvironmentFlare& source,float clock){
 if(source.type==24||source.type==25){
  const auto lit=cityAppearance.flashTextures[source.type-24];
  const auto* lookup=EnvironmentFrameOf(lit);
  if(!lookup)return false;
  const auto& animation=envAnimations[lookup->first];
  const float time=animation.base?envRealTime:clock;
  const auto frame=(unsigned(time*animation.fps)+lookup->second)%animation.frames.size();
  return animation.frames[frame]==lit;
 }
 if(source.type>=21&&source.type<=23){
  const bool cross=std::abs(source.direction.y)>std::abs(source.direction.x);
  const float t=std::fmod(clock+(cross?12.f:0.f),24.f);
  return source.type==(t<9.f?23u:t<11.f?22u:21u);
 }
 return source.type==12&&envNight>0.f;
}

// Native coronas provide the halo. Draw the physical illuminated face as well,
// so MW's stock flare palette cannot recolour signal lenses at short range.
static void DrawCityLensFaces(Vec3 eye,const D3DMATRIX& view,const D3DMATRIX& projection){
 if(!triCityBayStore||cityAppearance.lenses.empty())return;
 struct Vertex {Vec3 pos;DWORD color;};
 static std::vector<Vertex> vertices;
 vertices.clear();
 const auto gx=int(std::floor(eye.x/64)),gy=int(std::floor(eye.y/64));
 constexpr std::array<float,9> ringX={1,.7071f,0,-.7071f,-1,-.7071f,0,.7071f,1};
 constexpr std::array<float,9> ringY={0,.7071f,1,.7071f,0,-.7071f,-1,-.7071f,0};
 const float clock=std::max(envWorldTime,0.f);
 for(int x=gx-3;x<=gx+3;++x){
  for(auto it=envFlareGrid.lower_bound({x,gy-3});it!=envFlareGrid.end()&&it->first.first==x&&it->first.second<=gy+3;++it){
   for(auto index:it->second){
    const auto& l=envFlares[index];
    if(l.section<32768||!CityPhaseOn(l,clock))continue;
    auto toEye=Sub(eye,l.position);const float d2=Dot(toEye,toEye);
    if(d2<.04f||d2>160.f*160.f)continue;
    const bool traffic=l.type>=21&&l.type<=23;
    if(traffic&&Dot(toEye,l.direction)<0)continue;
    const float distance=std::sqrt(d2);
    const bool lamp=l.type==12;
    const float radius=lamp?.16f:.145f;
    const float lift=(lamp?.15f:.08f)/distance;
    Vec3 center{l.position.x+toEye.x*lift,l.position.y+toEye.y*lift,l.position.z+toEye.z*lift-(lamp?.10f:0.f)};
    const DWORD color=lamp?0xffffe5b8:l.type==23?0xff37ff4c:(l.type==21||l.type==25)?0xffff2420:0xffffac14;
    auto vertex=[&](float h,float v){
     return Vertex{{center.x+radius*(view._11*h+view._12*v),center.y+radius*(view._21*h+view._22*v),
                    center.z+radius*(view._31*h+view._32*v)},color};
    };
    for(unsigned i=0;i<8;++i){
     vertices.push_back({center,color});
     vertices.push_back(vertex(ringX[i],ringY[i]));
     vertices.push_back(vertex(ringX[i+1],ringY[i+1]));
    }
   }
  }
 }
 if(vertices.empty())return;
 D3DMATRIX identity{};identity._11=identity._22=identity._33=identity._44=1.f;
 device->SetVertexShader(nullptr);device->SetPixelShader(nullptr);
 device->SetTransform(D3DTS_WORLD,&identity);device->SetTransform(D3DTS_VIEW,&view);device->SetTransform(D3DTS_PROJECTION,&projection);
 device->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE);device->SetTexture(0,nullptr);
 device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
 device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE);
 device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
 device->SetRenderState(D3DRS_LIGHTING,FALSE);device->SetRenderState(D3DRS_FOGENABLE,FALSE);device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
 device->SetRenderState(D3DRS_ZENABLE,TRUE);device->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
 device->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);device->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
 device->SetRenderState(D3DRS_DEPTHBIAS,0);device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS,0);
 device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(vertices.size()/3),vertices.data(),sizeof(Vertex));
}
