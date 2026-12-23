#pragma once
#include "BayviewColor.generated.h"
#include "BayviewDepth.generated.h"

static bool BeginBayviewTerrainProjection(const D3DMATRIX& view,const D3DMATRIX& projection){
 static IDirect3DVertexShader9* shaders[2]{};
 const unsigned pass=envDepthPass?1:0;
 auto& shader=shaders[pass];
 if(!shader){
  const auto* bytes=pass?BayviewDepthCode:BayviewColorCode;
  if(FAILED(device->CreateVertexShader(reinterpret_cast<const DWORD*>(bytes),&shader)))return false;
 }
 if(FAILED(device->SetVertexShaderConstantF(9,&view._11,4))||
    FAILED(device->SetVertexShaderConstantF(13,&projection._11,4))||
    FAILED(device->SetVertexShader(shader)))return false;
 static bool reported[2]{};
 if(!reported[pass]){reported[pass]=true;Log("BAYVIEW_CAMERA_SPACE_DEPTH pass=%s",pass?"depth":"color");}
 return true;
}
