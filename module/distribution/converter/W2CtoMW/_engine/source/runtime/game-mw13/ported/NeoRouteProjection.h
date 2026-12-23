#pragma once
#include <vector>
#include "../NeoAI/Types.h"
// The car can back out of a barrier without rewinding committed progress.
// Keep the geometric search in the same bounded, already chosen CP road.
template<class Road> static bool NeoProject(const Road& road,const mwneo::Vehicle& v,float prior,float& station,float& error,float progressCorridor=24.f,float heightTolerance=5.f){
 float best=1e30f;bool found=false;
 // The authored line is a direction reference and may legitimately sit away
 // from the driven lane.  It must not, however, advance progress onto a later
 // parallel segment simply because that segment is inside the old 65 m search
 // radius.  Keep ordinary tracking within a broad road-width envelope; the
 // recovery projector handles larger deviations without committing progress.
 float low=std::max(0.f,prior-40),high=prior+std::clamp(std::abs(v.speed)*.7f+20,40.f,90.f);
 for(unsigned i=1;i<road.size();++i){auto a=road[i-1],b=road[i];if(b.station<low||a.station>high)continue;
  mwneo::Point pa{a.p[0],a.p[1],a.p[2]},delta{b.p[0]-a.p[0],b.p[1]-a.p[1],b.p[2]-a.p[2]};float n=mwneo::DotXZ(delta,delta);if(n<.001f)continue;
  float t=std::clamp(mwneo::DotXZ(mwneo::Sub(v.position,pa),delta)/n,0.f,1.f),s=a.station+t*(b.station-a.station);if(s<low||s>high)continue;
  mwneo::Point q{pa.x+t*delta.x,pa.y+t*delta.y,pa.z+t*delta.z};float d=mwneo::Distance(q,v.position);if(std::abs(q.y-v.position.y)>heightTolerance||d>progressCorridor)continue;
  float score=d+std::abs(s-prior)*.025f;if(score<best){best=score;station=std::max(prior,s);error=d;found=true;}
 }return found;
}
