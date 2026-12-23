#pragma once
#include <algorithm>
#include "../NeoAI/Types.h"
// Give four race cars distinct, modest lane preferences. Replanning blends
// toward them gradually; a car already far from the reference keeps its
// current lane so recovery is never pulled across the road. The lattice's
// wall/support/body checks remain authoritative.
static float NeoPreferredLane(unsigned slot,float lateral){
 constexpr float lanes[4]={-1.5f,1.5f,-4.5f,4.5f};
 if(!std::isfinite(lateral))return 0;
 if(fabs(lateral)>8)return std::clamp(lateral,-42.f,42.f);
 return std::clamp(lateral*.8f+lanes[slot%4]*.2f,-42.f,42.f);
}
// Prefer a natural-length checked preview over a tiny correction toward an
// old lane. Traffic risk remains dominant, and no unchecked arc is eligible.
static float NeoArcPreference(float look,float wanted,bool planned,float risk,float referencePenalty=1.f){
 // A supported avoidance line with at least 55% of the normal preview must
 // beat a distant authored centreline. Looking beyond an avoidance bulge
 // toward that centreline postpones steering until a post is too close.
 // Very short plans still lose to the full reference; traffic risk dominates.
 return risk+(planned?0.f:referencePenalty)+25.f*std::clamp((wanted-look)/std::max(wanted,1.f),0.f,1.f);
}
static float NeoInitialCurveLimit(const mwneo::Vehicle& v,const mwneo::Profile& p){
 if(!std::isfinite(v.steeringGain)||v.steeringGain<.35f||v.steeringGain>1.8f)return 0;
 float limit=mwneo::SteeringLimit(v.speed,p,v.steeringGain);
 return std::tan(limit*p.steeringLock)*v.steeringGain/p.wheelbase;
}
static bool NeoArcFeasible(const mwneo::Vehicle& v,const mwneo::Profile& p,mwneo::Point goal){
 auto delta=mwneo::Sub(goal,v.position);float square=mwneo::DotXZ(delta,delta);
 if(square<16||mwneo::DotXZ(mwneo::UnitXZ(v.heading),delta)<2)return false;
 float curve=2*std::abs(mwneo::CrossXZ(mwneo::UnitXZ(v.heading),delta))/square;
 if(!std::isfinite(v.steeringGain)||v.steeringGain<.35f||v.steeringGain>1.8f)return false;
 // The driver already compensates this learned response. Geometry must use
 // the same car-specific gain before declaring its target achievable.
 float steering=std::atan(p.wheelbase*curve/v.steeringGain)/p.steeringLock;
 float limit=mwneo::SteeringLimit(v.speed,p,v.steeringGain);
 return steering<=limit+.001f;
}
