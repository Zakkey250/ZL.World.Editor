#pragma once
static bool YellowCurvePoint(const std::vector<YellowRecoveryPoint>& road,float station,float* p){
 if(road.size()<2||!std::isfinite(station))return false;
 station=std::clamp(station,0.f,road.back().station);
 for(unsigned i=1;i<road.size();++i){auto& a=road[i-1];auto& b=road[i];if(b.station<station)continue;float span=b.station-a.station;if(span<.001f)continue;
  float t=std::clamp((station-a.station)/span,0.f,1.f);for(unsigned k=0;k<3;++k)p[k]=a.p[k]+t*(b.p[k]-a.p[k]);return true;}return false;
}
static bool YellowRouteCurvature(const std::vector<YellowRecoveryPoint>& road,float station,float speed,float& curvature){
 if(road.size()<2||!std::isfinite(station)||!std::isfinite(speed)||station<0||station>road.back().station)return false;
 float horizon=std::clamp(fabs(speed)*1.2f+20,40.f,140.f),end=std::min(road.back().station,station+horizon);curvature=0;
 // Overlapping 30m windows remove node-boundary impulses without smoothing
 // away real corners, forks or U-turns. Only the current ordered road is used.
 for(float s=station;s<end;s+=10){float a[3],b[3],c[3];
  if(!YellowCurvePoint(road,std::max(0.f,s-15),a)||!YellowCurvePoint(road,s,b)||!YellowCurvePoint(road,std::min(road.back().station,s+15),c))return false;
  float ux=b[0]-a[0],uz=b[2]-a[2],vx=c[0]-b[0],vz=c[2]-b[2];
  float ab=std::hypot(ux,uz),bc=std::hypot(vx,vz),ac=std::hypot(c[0]-a[0],c[2]-a[2]);if(ab<1||bc<1)continue;
  float turn=std::atan2(fabs(ux*vz-uz*vx),ux*vx+uz*vz);
  float value=ac>1?2*fabs(ux*vz-uz*vx)/(ab*bc*ac):0;
  if(turn>2.2f)value=std::max(value,turn/std::max(10.f,(ab+bc)*.5f));
  // Feed the native speed planner one distance-aware curve estimate.
  // A distant corner does not impose its apex speed at the current position.
  float distance=std::max(0.f,s-station-15.f);
  value=value/(1.f+distance*value);
  curvature=std::max(curvature,value);
 }return std::isfinite(curvature);
}
