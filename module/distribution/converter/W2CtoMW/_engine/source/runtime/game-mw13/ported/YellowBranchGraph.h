#pragma once
#include <array>
#include <vector>
#include <cmath>
#include <map>
#include "YellowBranchPolicy.h"
struct YellowLocalAlternative {unsigned start=0,end=0,priority=0;std::vector<std::array<float,3>> points;};
// Alternatives must depart and merge in the ordered CP direction. Reject
// generated out-and-back shortcut spurs before the random choice is made.
static bool YellowForwardAlternative(const std::vector<std::array<float,3>>& main,const YellowLocalAlternative& r){
 if(r.start>=r.end||r.end>=main.size()||r.points.size()<2)return false;
 auto dot=[](const auto& a,const auto& b,const auto& c){float ux=b[0]-a[0],uz=b[2]-a[2],vx=c[0]-b[0],vz=c[2]-b[2];float n=std::hypot(ux,uz)*std::hypot(vx,vz);return n>.01f?(ux*vx+uz*vz)/n:1.f;};
 if(r.start&&dot(main[r.start-1],r.points.front(),r.points[1])<-.25f)return false;
 if(r.end+1<main.size()&&dot(r.points[r.points.size()-2],r.points.back(),main[r.end+1])<-.25f)return false;
 for(unsigned i=1;i+1<r.points.size();++i)if(dot(r.points[i-1],r.points[i],r.points[i+1])<-.85f)return false;
 std::map<std::array<int,3>,unsigned> visited;std::vector<float> travel(r.points.size(),0);
 for(unsigned i=0;i<r.points.size();++i){const auto& p=r.points[i];if(i){const auto& q=r.points[i-1];travel[i]=travel[i-1]+std::hypot(p[0]-q[0],p[2]-q[2]);}std::array<int,3> cell{int(std::floor(p[0]*2)),int(std::floor(p[1])),int(std::floor(p[2]*2))};
  for(int x=-1;x<=1;++x)for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z){auto it=visited.find({cell[0]+x,cell[1]+y,cell[2]+z});if(it==visited.end()||it->second+1>=i||travel[i]-travel[it->second]<5)continue;const auto& q=r.points[it->second];float dx=p[0]-q[0],dz=p[2]-q[2];if(dx*dx+dz*dz<.25f&&fabs(p[1]-q[1])<1)return false;}
  visited[cell]=i;
 }
 return true;
}
// Select local departures independently; never enumerate their Cartesian product.
static bool YellowComposeLocalBranches(const std::vector<std::array<float,3>>& main,const std::vector<YellowLocalAlternative>& alternatives,unsigned key,unsigned hash,unsigned leg,unsigned seed,unsigned lap,std::vector<std::array<float,3>>& output){
 output.clear();unsigned offset=0;
 auto append=[&](const std::array<float,3>& p){if(!output.empty()){float gap=0;for(unsigned k=0;k<3;++k){float d=p[k]-output.back()[k];gap+=d*d;}if(gap<.0001f)return;}output.push_back(p);};
 for(unsigned i=0;i<alternatives.size();){unsigned end=i+1,a=alternatives[i].start;
  while(end<alternatives.size()&&alternatives[end].start==a)++end;
  if(a>=offset||(offset&&a==offset-1)){std::vector<unsigned> forward;
   for(unsigned j=i;j<end;++j){const auto& r=alternatives[j];bool allowed=true;
    if(offset&&a==offset-1&&output.size()>1&&r.points.size()>1){const auto& u=output[output.size()-2];const auto& v=output.back();const auto& w=r.points[1];float ux=v[0]-u[0],uz=v[2]-u[2],vx=w[0]-v[0],vz=w[2]-v[2],n=std::hypot(ux,uz)*std::hypot(vx,vz);allowed=n>.01f&&(ux*vx+uz*vz)/n>=-.25f;}
    // Priority 1 is an editor-authored discouraged route. Keep it available,
    // but admit it only one quarter as often as normal alternatives.
    if(allowed&&(alternatives[j].priority==0||YellowBranchChoice(key,hash,leg^(a*0x45D9F3Bu)^(j*0x27D4EB2Fu),3,seed,lap)==3))forward.push_back(j);
   }
   unsigned choice=YellowBranchChoice(key,hash,leg^(a*0x9E3779B9u),unsigned(forward.size()),seed,lap);
   if(choice){const auto& route=alternatives[forward[choice-1]];
    if(route.start>=route.end||route.end>=main.size()||route.points.size()<2)return false;
    for(unsigned n=offset;n<a;++n)append(main[n]);for(const auto& p:route.points)append(p);offset=route.end+1;
   }
  }i=end;
 }
 for(unsigned n=offset;n<main.size();++n)append(main[n]);return output.size()>=2&&output.size()<=8192;
}
