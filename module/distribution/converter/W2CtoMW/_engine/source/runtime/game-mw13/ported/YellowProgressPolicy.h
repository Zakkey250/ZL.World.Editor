#pragma once
#include <cmath>
#include <algorithm>
static bool YellowProgressDistance(float graphLength,float station,float nativeLength,float& remaining){
 if(!std::isfinite(graphLength)||!std::isfinite(station)||!std::isfinite(nativeLength)||graphLength<=.01f||station<0||station>graphLength+.01f||nativeLength<=.01f||nativeLength>200000)return false;
 remaining=nativeLength*(1.f-std::clamp(station/graphLength,0.f,1.f));return std::isfinite(remaining);
}
