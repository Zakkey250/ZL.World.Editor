#pragma once

// Draw the source-selected skyline after the sky and before foreground terrain.
static void DrawBayviewPanorama(Vec3 eye,const D3DMATRIX& clip,const D3DMATRIX& projection,bool shaded){
 if(!envMotionsReady||bayviewBackdrop.empty())return;
 std::bitset<2048> visible;
 for(const auto& zone:bayviewBackdropZones)
  if(zone.contains(eye))for(unsigned id:zone.instances)visible.set(id);
 if(visible.none())return;
 const auto farClip=coast_lod::FarClip(clip,projection);
 const RenderFrustum frustum(farClip);
 // Fixed-function draws take a projection separately. FarClip uses the same
 // linear remapping of clip Z and W for combined and projection matrices.
 if(shaded)device->SetVertexShaderConstantF(0,&farClip._11,4);
 else {auto farProjection=coast_lod::FarClip(projection,projection);device->SetTransform(D3DTS_PROJECTION,&farProjection);}
 EnvironmentMeshLights lights;lights.day.fill(~0u);lights.night.fill(~0u);
 unsigned triangles=0;
 for(unsigned i=0;i<bayviewBackdrop.size();i++){
  if(!visible.test(i))continue;
  const auto& item=bayviewBackdrop[i];
  DrawEnvironmentModel(envModels.at(item.model),item.world,frustum,shaded,lights,&triangles);
 }
 auto identity=EnvironmentIdentity();
 if(shaded){device->SetVertexShaderConstantF(0,&clip._11,4);device->SetVertexShaderConstantF(5,&identity._11,4);}
 else {device->SetTransform(D3DTS_PROJECTION,&projection);device->SetTransform(D3DTS_WORLD,&identity);}
 static bool reported=false;
 if(!reported&&triangles&&!envDepthPass){reported=true;Log("BAYVIEW_PANORAMA_DRAW triangles=%u eye=%.1f,%.1f,%.1f",triangles,eye.x,eye.y,eye.z);}
}
