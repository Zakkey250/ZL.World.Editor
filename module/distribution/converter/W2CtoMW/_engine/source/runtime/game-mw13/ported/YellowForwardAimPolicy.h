#pragma once
struct YellowForwardAimContext {const std::vector<YellowRecoveryPoint>* road;float station;float position[3];};
static bool YellowForwardAim(Vec3 goal,void* raw){
 const auto& c=*static_cast<YellowForwardAimContext*>(raw);const auto& road=*c.road;
 float best=1e30f,selected=-1;const float lower=std::max(0.f,c.station-80),upper=std::min(road.back().station,c.station+160);
 for(unsigned i=1;i<road.size();++i){const auto& a=road[i-1];const auto& b=road[i];if(b.station<lower||a.station>upper)continue;
  float dx=b.p[0]-a.p[0],dz=b.p[2]-a.p[2],square=dx*dx+dz*dz;if(square<.001f)continue;
  float t=std::clamp(((goal.x-a.p[0])*dx+(goal.z-a.p[2])*dz)/square,0.f,1.f),s=a.station+t*(b.station-a.station);if(s<lower||s>upper)continue;
  float ex=goal.x-a.p[0]-t*dx,ez=goal.z-a.p[2]-t*dz,ey=goal.y-a.p[1]-t*(b.p[1]-a.p[1]);if(fabs(ey)>5)continue;
  float score=ex*ex+ez*ez+ey*ey;
  if(score<best){best=score;selected=s;}
 }
 if(selected<c.station+std::min(2.f,std::max(.1f,road.back().station-c.station)))return false;
 // Lateral freedom never permits a target behind the current ordered tangent.
 for(unsigned i=1;i<road.size();++i){const auto& a=road[i-1];const auto& b=road[i];if(b.station<=c.station)continue;float dx=b.p[0]-a.p[0],dz=b.p[2]-a.p[2],n=std::hypot(dx,dz);if(n<.01f)continue;
  return ((goal.x-c.position[0])*dx+(goal.z-c.position[2])*dz)/n>=-1.f;
 }return false;
}
