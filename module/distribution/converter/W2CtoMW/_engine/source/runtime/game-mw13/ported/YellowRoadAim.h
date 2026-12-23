#pragma once
static bool YellowRoadAim(const std::vector<YellowRecoveryPoint>& route,float station,float horizon,float* target){
 if(route.size()<2||!std::isfinite(station)||!std::isfinite(horizon)||station<0||station>=route.back().station)return false;
 unsigned first=1;while(first+1<route.size()&&route[first].station<=station)++first;
 auto& start=route[first-1];auto& end=route[first];float length=end.station-start.station;if(length<.001f)return false;
 float t=(station-start.station)/length,origin[3];for(unsigned k=0;k<3;++k)origin[k]=start.p[k]+t*(end.p[k]-start.p[k]);
 // Sampling follows cumulative distance across seams. Bend safety belongs to
 // the chord/collision checks, rather than stopping at a segment endpoint.
 float aim=std::min(route.back().station,station+std::max(0.f,horizon));
 // A zero horizon samples the route origin for corridor calculations.
 if(horizon>0&&aim<station+2)return false;
 for(unsigned i=first;i<route.size();++i){auto& a=route[i-1];auto& b=route[i];if(b.station<aim)continue;
  float span=b.station-a.station;if(span<.001f)continue;float q=std::max(0.f,std::min(1.f,(aim-a.station)/span));
  for(unsigned k=0;k<3;++k)target[k]=a.p[k]+q*(b.p[k]-a.p[k]);return true;
 }return false;
}
