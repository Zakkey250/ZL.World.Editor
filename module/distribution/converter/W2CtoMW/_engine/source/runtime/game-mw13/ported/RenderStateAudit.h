#pragma once
// Read-only, opt-in and rate-limited. Call Capture only inside the logging gate.
struct RenderStateAudit {
 DWORD render[20]{},sampler[16][8]{},stage[2][7]{};
 float vertex[256][4]{},pixel[224][4]{};
 uintptr_t objects[23]{};unsigned streamOffset=0,streamStride=0;DWORD fvf=0;
 D3DVIEWPORT9 viewport{};
 void Capture(IDirect3DDevice9* dev){
  const D3DRENDERSTATETYPE states[]{D3DRS_ZENABLE,D3DRS_ZWRITEENABLE,D3DRS_ZFUNC,D3DRS_ALPHATESTENABLE,D3DRS_ALPHAREF,D3DRS_ALPHAFUNC,D3DRS_ALPHABLENDENABLE,D3DRS_SRCBLEND,D3DRS_DESTBLEND,D3DRS_BLENDOP,D3DRS_CULLMODE,D3DRS_COLORWRITEENABLE,D3DRS_DEPTHBIAS,D3DRS_SLOPESCALEDEPTHBIAS,D3DRS_STENCILENABLE,D3DRS_SCISSORTESTENABLE,D3DRS_LIGHTING,D3DRS_FOGENABLE,D3DRS_CLIPPLANEENABLE,D3DRS_CLIPPING};
  const D3DSAMPLERSTATETYPE samplers[]{D3DSAMP_ADDRESSU,D3DSAMP_ADDRESSV,D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_MIPFILTER,D3DSAMP_MAXMIPLEVEL,D3DSAMP_MIPMAPLODBIAS,D3DSAMP_BORDERCOLOR};
  const D3DTEXTURESTAGESTATETYPE stages[]{D3DTSS_COLOROP,D3DTSS_COLORARG1,D3DTSS_COLORARG2,D3DTSS_ALPHAOP,D3DTSS_ALPHAARG1,D3DTSS_ALPHAARG2,D3DTSS_TEXTURETRANSFORMFLAGS};
  for(unsigned n=0;n<20;++n)dev->GetRenderState(states[n],&render[n]);
  for(unsigned n=0;n<16;++n){IDirect3DBaseTexture9* texture=nullptr;dev->GetTexture(n,&texture);objects[n]=uintptr_t(texture);if(texture)texture->Release();for(unsigned k=0;k<8;++k)dev->GetSamplerState(n,samplers[k],&sampler[n][k]);}
  for(unsigned n=0;n<2;++n)for(unsigned k=0;k<7;++k)dev->GetTextureStageState(n,stages[k],&stage[n][k]);
  dev->GetVertexShaderConstantF(0,vertex[0],256);dev->GetPixelShaderConstantF(0,pixel[0],224);dev->GetViewport(&viewport);dev->GetFVF(&fvf);
  IDirect3DVertexShader9* vs=nullptr;dev->GetVertexShader(&vs);objects[16]=uintptr_t(vs);if(vs)vs->Release();
  IDirect3DPixelShader9* ps=nullptr;dev->GetPixelShader(&ps);objects[17]=uintptr_t(ps);if(ps)ps->Release();
  IDirect3DVertexDeclaration9* decl=nullptr;dev->GetVertexDeclaration(&decl);objects[18]=uintptr_t(decl);if(decl)decl->Release();
  IDirect3DVertexBuffer9* vb=nullptr;dev->GetStreamSource(0,&vb,&streamOffset,&streamStride);objects[19]=uintptr_t(vb);if(vb)vb->Release();
  IDirect3DIndexBuffer9* ib=nullptr;dev->GetIndices(&ib);objects[20]=uintptr_t(ib);if(ib)ib->Release();
  IDirect3DSurface9* color=nullptr;dev->GetRenderTarget(0,&color);objects[21]=uintptr_t(color);if(color)color->Release();
  IDirect3DSurface9* depth=nullptr;dev->GetDepthStencilSurface(&depth);objects[22]=uintptr_t(depth);if(depth)depth->Release();
 }
 unsigned Differences(const RenderStateAudit& other)const{
  return (memcmp(render,other.render,sizeof(render))?1u:0u)|(memcmp(sampler,other.sampler,sizeof(sampler))?2u:0u)|(memcmp(stage,other.stage,sizeof(stage))?4u:0u)|(memcmp(vertex,other.vertex,sizeof(vertex))?8u:0u)|(memcmp(pixel,other.pixel,sizeof(pixel))?16u:0u)|(memcmp(objects,other.objects,sizeof(objects))?32u:0u)|(memcmp(&viewport,&other.viewport,sizeof(viewport))?64u:0u)|((streamOffset!=other.streamOffset||streamStride!=other.streamStride||fvf!=other.fvf)?128u:0u);
 }
};
