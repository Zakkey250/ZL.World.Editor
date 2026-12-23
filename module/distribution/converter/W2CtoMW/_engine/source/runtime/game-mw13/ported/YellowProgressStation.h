#pragma once
// Ranking measures the physical car position. Its station may move backwards;
// the driving cursor's monotonic look-ahead must not become race progress.
static bool YellowProgressStation(const std::vector<YellowRecoveryPoint>& road,const float* p,float prior,float& station,float* matchScore=nullptr){
 if(road.size()<2||!p||!std::isfinite(prior)||prior<0)return false;
 for(unsigned k=0;k<3;++k)if(!std::isfinite(p[k]))return false;
 float lower=std::max(0.f,prior-80),upper=std::min(road.back().station,prior+160),best=1e30f;bool found=false;
 for(unsigned i=1;i<road.size();++i){auto& a=road[i-1];auto& b=road[i];if(b.station<lower||a.station>upper)continue;
  float square=0,dot=0;for(unsigned k=0;k<3;++k){float d=b.p[k]-a.p[k];square+=d*d;dot+=(p[k]-a.p[k])*d;}
  if(square<.001f)continue;float t=std::clamp(dot/square,0.f,1.f),s=a.station+t*(b.station-a.station);if(s<lower||s>upper)continue;
  float error=0,height=0;for(unsigned k=0;k<3;++k){float d=a.p[k]+t*(b.p[k]-a.p[k])-p[k];error+=d*d;if(k==1)height=fabs(d);}
  if(height>5||error>6400)continue;float score=std::sqrt(error)+fabs(s-prior)*.002f;
  if(score<best){best=score;station=s;found=true;if(matchScore)*matchScore=score;}
 }return found;
}
