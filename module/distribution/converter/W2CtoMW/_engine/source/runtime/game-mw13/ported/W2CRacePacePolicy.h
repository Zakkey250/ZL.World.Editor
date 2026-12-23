#pragma once
#include <algorithm>
#include <cmath>
inline float W2CRacePaceSpeed(float native,float gap,float playerSpeed,float curvature){
 if(!std::isfinite(native)||!std::isfinite(gap)||!std::isfinite(playerSpeed)||!std::isfinite(curvature)||native<20||gap<=30||playerSpeed<0||fabs(curvature)>.02f)return native;
 const float cap=fabs(curvature)>.005f?native*1.15f:std::min(100.f,std::max(native+10,native*1.6f));
 const float desired=playerSpeed*1.1f+std::min(20.f,gap*.008f);
 return std::max(native,std::min(cap,desired));
}
