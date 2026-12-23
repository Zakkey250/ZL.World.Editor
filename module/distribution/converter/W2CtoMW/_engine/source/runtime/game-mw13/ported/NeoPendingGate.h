#pragma once
// A reference continuing into the next leg cannot replace a real native CP
// callback. Reacquire a missed gate behind its plane before driving on.
static bool NeoPendingGatePassed(const std::vector<YellowRecoveryPoint>& road,const YellowGatePassage& gate,const mwneo::Vehicle& vehicle,float committed){
 if(!gate.active||road.size()<2||!mwneo::Finite(vehicle.position)||!std::isfinite(committed)||committed<road.back().station-4)return false;
 const auto& last=road.back();const auto& prior=road[road.size()-2];
 float tx=last.p[0]-prior.p[0],tz=last.p[2]-prior.p[2];
 float approach=tx*gate.normal.x+tz*gate.normal.z;
 if(!std::isfinite(approach)||fabs(approach)<.001f)return false;
 float dx=vehicle.position.x-gate.center.x,dz=vehicle.position.z-gate.center.z;
 if(std::hypot(dx,dz)>160||fabs(vehicle.position.y-gate.center.y)>std::max(8.f,gate.halfHeight))return false;
 float crossed=(dx*gate.normal.x+dz*gate.normal.z)*(approach>0?1.f:-1.f);
 return crossed>12.f+vehicle.halfLength;
}
