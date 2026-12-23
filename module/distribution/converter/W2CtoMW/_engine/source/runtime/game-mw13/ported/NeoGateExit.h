#pragma once
// Geometry reference past the final trigger. Native gate crossing remains the
// sole authority for finishing; the driving planner still checks every arc.
static bool NeoFinalGateExit(const std::vector<YellowRecoveryPoint>& road,const YellowGatePassage& gate,std::vector<YellowRecoveryPoint>& trajectory){
 if(road.size()<2||!gate.active)return false;
 auto end=road.back();const auto& previous=road[road.size()-2];
 auto direction=mwneo::UnitXZ({end.p[0]-previous.p[0],0,end.p[2]-previous.p[2]});
 if(mwneo::LengthXZ(direction)<.9f)return false;
 // A trigger inconsistent with the authored endpoint cannot authorize an
 // invented continuation; leave it blocked for the normal recovery path.
 Vec3 delta{end.p[0]-gate.center.x,end.p[1]-gate.center.y,end.p[2]-gate.center.z};
 if(std::hypot(delta.x,delta.z)>gate.halfWidth+20||fabs(delta.y)>std::max(gate.halfHeight,8.f))return false;
 trajectory=road;
 for(unsigned i=1;i<=12;++i){float distance=i*6.f;trajectory.push_back({{end.p[0]+direction.x*distance,end.p[1],end.p[2]+direction.z*distance},end.station+distance});}
 return true;
}
