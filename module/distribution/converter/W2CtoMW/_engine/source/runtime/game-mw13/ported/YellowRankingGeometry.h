#pragma once
#include "YellowProgressStation.h"
// Every alternative shares its departure/merge coordinates with the main
// route. Map its physical arc length to that same main-station interval so
// progress is continuous at both junctions, independent of branch length.
static bool YellowRankingAlternative(const std::vector<YellowRecoveryPoint>& main,
 const std::vector<std::array<float,3>>& points,unsigned start,unsigned end,
 std::vector<YellowRecoveryPoint>& out){
 out.clear();if(start>=end||end>=main.size()||points.size()<2)return false;
 float span=main[end].station-main[start].station;if(!std::isfinite(span)||span<=0)return false;
 std::vector<float> lengths(points.size(),0);
 for(unsigned i=0;i<points.size();++i){for(float v:points[i])if(!std::isfinite(v))return false;
  if(i){float sum=0;for(unsigned k=0;k<3;++k){float d=points[i][k]-points[i-1][k];sum+=d*d;}lengths[i]=lengths[i-1]+std::sqrt(sum);}}
 if(!std::isfinite(lengths.back())||lengths.back()<.01f)return false;
 for(unsigned endpoint:{0u,unsigned(points.size()-1)}){const auto& anchor=main[endpoint?end:start];float gap=0;for(unsigned k=0;k<3;++k){float d=anchor.p[k]-points[endpoint][k];gap+=d*d;}if(gap>.0001f)return false;}
 out.reserve(points.size());for(unsigned i=0;i<points.size();++i){YellowRecoveryPoint q{};for(unsigned k=0;k<3;++k)q.p[k]=points[i][k];q.station=main[start].station+span*lengths[i]/lengths.back();out.push_back(q);}
 out.front().station=main[start].station;out.back().station=main[end].station;return true;
}
static bool YellowRankingProject(const std::vector<std::vector<YellowRecoveryPoint>>& routes,
 const float* position,float prior,float& station,unsigned& route){
 float best=1e30f;bool found=false;
 for(unsigned i=0;i<routes.size();++i){float s=0,score=0;
  if(YellowProgressStation(routes[i],position,prior,s,&score)&&score<best){best=score;station=s;route=i;found=true;}}
 return found;
}
