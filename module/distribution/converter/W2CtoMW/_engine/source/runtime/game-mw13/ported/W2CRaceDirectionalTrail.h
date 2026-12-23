#pragma once
#include "../../../NFSMWNativeFreeRoamRacers/include/EncounterCustomAI.h"

namespace w2c_race_ai {
using namespace native_freeroam::encounter_custom;
namespace battle=native_freeroam::battle;
// Direction guidance, not mandatory checkpoints or a traffic-road path.
class DirectionalTrail {
public:
    static constexpr std::size_t Capacity=2048;
    void Reset() noexcept {first_=count_=0;nextId_=1;targetId_=0;sampled_=false;latest_={};tangent_={};}
    bool Record(Point player,Point heading) noexcept {
        if(!battle::Finite(player)||!battle::Finite(heading)) return false;
        if(sampled_&&battle::Length(battle::Sub(player,latest_))>80) {
            Reset();Record(player,heading);return false;
        }
        const auto movement=battle::Sub(player,latest_);
        if(!sampled_) tangent_=battle::UnitXZ(heading);
        else if(battle::Length(movement)>.1f) tangent_=battle::UnitXZ(movement);
        latest_=player;sampled_=true;
        if(count_&&battle::Length(battle::Sub(player,At(count_-1).position))<2) return true;
        // Old points are expendable; never freeze on unvisited-buffer overflow.
        if(count_==Capacity) {first_=(first_+1)%Capacity;--count_;}
        points_[(first_+count_)%Capacity]={player,tangent_,nextId_++};++count_;return true;
    }
    Destination Select(Point rival,float speed,Point forward) noexcept {
        if(!count_||!battle::Finite(rival)||!battle::Finite(forward)||!std::isfinite(speed)) return {};
        forward=battle::UnitXZ(forward);
        if(battle::Length(forward)<.9f) return {};
        std::size_t best=0;float bestT=0,bestScore=1e30f,arc=0;
        bool matched=false;
        // Bounded local reacquisition, not a global nearest point on a loop.
        for(std::size_t i=0;i+1<count_&&i<Capacity&&arc<=16000;++i) {
            const auto a=At(i).position,leg=battle::Sub(At(i+1).position,a);
            const float length=battle::Length(leg),square=battle::DotXZ(leg,leg);
            arc+=length;if(square<.01f) continue;
            if(battle::DotXZ(forward,battle::UnitXZ(leg))<.15f) continue;
            const auto offset=battle::Sub(rival,a);
            const float t=std::clamp(battle::DotXZ(offset,leg)/square,0.f,1.f);
            const Point projected{a.x+t*leg.x,a.y+t*leg.y,a.z+t*leg.z};
            const auto error=battle::Sub(rival,projected);
            const float lateral=std::hypot(error.x,error.z);
            if(lateral>12||std::abs(error.y)>5) continue;
            const float score=lateral+arc*.002f;
            if(score<bestScore) {matched=true;bestScore=score;best=i;bestT=t;}
        }
        // W2C must reacquire an actual recorded segment, never invent a heading.
        if(!matched) return {};
        first_=(first_+best)%Capacity;count_-=best;
        const float lookAhead=std::clamp(std::abs(speed)*1.2f+20.f,40.f,140.f);
        Point goal=At(0).position,routeDirection=At(0).heading;
        std::size_t target=0;
        if(matched&&count_>1) {
            const auto leg=battle::Sub(At(1).position,goal);
            goal={goal.x+leg.x*bestT,goal.y+leg.y*bestT,goal.z+leg.z*bestT};
            routeDirection=battle::UnitXZ(leg);
            float remaining=lookAhead;
            for(std::size_t i=1;i<count_&&i<=96;++i) {
                const auto span=battle::Sub(At(i).position,goal);
                const auto offset=battle::Sub(At(i).position,At(0).position);
                const float lateral=std::abs(offset.x*routeDirection.z-offset.z*routeDirection.x);
                if(i>1&&(battle::DotXZ(routeDirection,battle::UnitXZ(span))<.97f||lateral>2)) break;
                const float length=battle::Length(span);target=i;
                if(length>remaining&&length>.01f) {
                    const float t=remaining/length;
                    goal={goal.x+t*span.x,goal.y+t*span.y,goal.z+t*span.z};break;
                }
                goal=At(i).position;remaining-=length;
                if(remaining<=0) break;
            }
        }
        const auto delta=battle::Sub(goal,rival);
        const auto desired=battle::UnitXZ(delta);
        if(battle::Length(delta)<5||battle::DotXZ(forward,desired)<.15f||battle::Length(desired)<.9f) return {};
        targetId_=At(target).id;
        // Actual recorded position with its elevation; no synthetic straight cut.
        return {goal,desired,true};
    }
    std::size_t size() const noexcept {return count_;}
    std::uint64_t cursor() const noexcept {return count_?At(0).id:0;}
    std::uint64_t target() const noexcept {return targetId_;}
    bool blocked() const noexcept {return false;}
private:
    struct Node {Point position{},heading{};std::uint64_t id=0;};
    const Node& At(std::size_t n) const noexcept {return points_[(first_+n)%Capacity];}
    std::array<Node,Capacity> points_{};
    std::size_t first_=0,count_=0;
    std::uint64_t nextId_=1,targetId_=0;
    bool sampled_=false;
    Point latest_{},tangent_{};
};
}
