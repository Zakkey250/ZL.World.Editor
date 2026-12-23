#pragma once
static bool YellowRecoveryDue(float age,float slow,float reverse=0,float stagnant=0){return slow>=6||age>=12||reverse>=3||stagnant>=12;}
static bool YellowInternalGuidePassed(float guide,float station,bool physicalEnd){return !physicalEnd&&station>guide+2;}
static bool YellowWrongWayProgress(bool confident,float furthest,float station){return confident&&furthest-station>20;}
static int YellowLeaderCandidate(int aiLeg,int playerLeg,bool confident,float aiStation,float playerStation){
 if(aiLeg<playerLeg)return 1;if(aiLeg>playerLeg)return 2;
 if(!confident)return 0;if(playerStation-aiStation>30)return 1;if(aiStation-playerStation>30)return 2;return 0;
}
// Monotone progress within one real CP leg. Never select a future crossing by
// nearest distance or advance a physical checkpoint from a navigation point.
static bool YellowPointPassed(const float* position,const float* prior,const float* point){
 const float dx=position[0]-point[0],dy=position[1]-point[1],dz=position[2]-point[2];
 if(fabs(dy)>6)return false;
 if(dx*dx+dz*dz<=64)return true;
 const float x=point[0]-prior[0],z=point[2]-prior[2],square=x*x+z*z;
 return square>.01f&&dx*x+dz*z>=0&&fabs(dx*z-dz*x)/sqrtf(square)<15;
}
static int YellowGoalLeg(const std::vector<std::vector<YellowNavPoint>>& legs,const float* p,int minimum){
 if(minimum<0)return -1;
 for(unsigned i=unsigned(minimum);i<legs.size();++i){if(legs[i].empty())continue;float delta=0;for(unsigned j=0;j<3;++j)delta+=fabs(legs[i].back().p[j]-p[j]);if(delta<=.1f)return int(i);}
 return -1;
}
