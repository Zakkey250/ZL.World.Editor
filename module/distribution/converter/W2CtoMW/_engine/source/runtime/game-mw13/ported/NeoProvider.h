#pragma once
#include "../NeoAI/RouteGraph.h"
#include "NeoBody.h"
#include "NeoRouteProjection.h"
#include "NeoManeuverPlanner.h"
#include "NeoArcPreference.h"
#include "../NeoAI/RespawnHistory.h"
#include "../NeoAI/RecoveryAnchor.h"
// Independent race/progress/choice state. Only immutable authored geometry and
// collision query primitives are shared with CustomAI.
struct NeoAuthoredObstacle {float p[3]{},heading[3]{},halfWidth=0,halfLength=0,halfHeight=0;};
struct NeoCourse {unsigned hash=0;std::vector<mwneo::Graph> legs;std::vector<NeoAuthoredObstacle> obstacles;};
static NeoCourse neoCourse;
struct NeoRoad {std::vector<YellowRecoveryPoint> points;std::vector<unsigned> flags;bool branched=false;};
struct NeoProviderState {
 unsigned key=0,hash=0,lap=~0u;void* race=nullptr;int leg=-1;float station=0;unsigned seed=0;
 std::map<int,NeoRoad> roads;std::vector<YellowRecoveryPoint> through,grounded;YellowRacingLine line;ULONGLONG planned=0,logged=0,snapshotAt=0;float buildMs=0;
 double queryTotal=0,queryMax=0;unsigned queryCount=0;
 NeoManeuverCache reverseCache{},forwardCache{};
 NeoEscapeCommit escape{};
 mwneo::RespawnHistory respawnHistory{};
 mwneo::RecoveryAnchor recoveryAnchor{};
 std::set<int> mainFallbackLegs;
 ULONGLONG blockedSince=0;
 ULONGLONG lastClearAt=0;
 unsigned curveFits=0,curveRejects=0;
};
static NeoProviderState neoProviders[16];
static const std::vector<std::pair<Vec3,Vec3>>& YellowBarrierSnapshot();
#include "NeoLinePlanner.h"
static float NeoVehicleForwardSpeed(BYTE* vehicle,mwneo::Point direction){
 NeoBodyMotion body;if(!NeoReadBody(vehicle,body))return 0;
 return mwneo::DotXZ({body.velocity[0],body.velocity[1],body.velocity[2]},mwneo::UnitXZ(direction));
}
static bool NeoLoadCourse(unsigned hash){
 if(neoCourse.hash==hash)return !neoCourse.legs.empty();
 if(!LoadYellowNavigation(hash)||!LoadYellowRecoveryRoute(hash))return false;
 NeoCourse candidate;candidate.hash=hash;
 for(unsigned leg=0;leg<yellowRecoveryLegs.size();++leg){
  mwneo::Graph graph;const auto& main=yellowRecoveryLegs[leg];if(main.size()<2)return false;
  std::vector<unsigned> ids;ids.reserve(main.size());
  for(const auto& p:main){mwneo::Point point{p.p[0],p.p[1],p.p[2]};
   if(!ids.empty()&&mwneo::Distance(graph.nodes[ids.back()].position,point)<.01f)ids.push_back(ids.back());
   else ids.push_back(graph.AddNode(point,mwneo::Main|mwneo::ReverseForbidden));
  }
  for(unsigned i=1;i<main.size();++i)if(ids[i-1]!=ids[i]&&!graph.AddEdge(ids[i-1],ids[i],mwneo::Main|mwneo::ReverseForbidden,0))return false;
  if(leg<yellowLocalBranchLegs.size())for(unsigned a=0;a<yellowLocalBranchLegs[leg].size();++a){
   const auto& alternative=yellowLocalBranchLegs[leg][a];unsigned prior=ids[alternative.start];
   for(unsigned j=1;j<alternative.points.size();++j){auto p=alternative.points[j];
    if(mwneo::Distance(graph.nodes[prior].position,{p[0],p[1],p[2]})<.01f&&j+1<alternative.points.size())continue;
    if(j+1<alternative.points.size()&&mwneo::Distance(graph.nodes[ids[alternative.end]].position,{p[0],p[1],p[2]})<.01f)continue;
    unsigned next=j+1==alternative.points.size()?ids[alternative.end]:graph.AddNode({p[0],p[1],p[2]},mwneo::Branch|mwneo::ReverseForbidden);
    if(prior==next)continue;
    if(!graph.AddEdge(prior,next,mwneo::Branch|mwneo::ReverseForbidden,a+1))return false;prior=next;
   }
  }
  graph.finish=ids.back();if(!graph.Validate())return false;candidate.legs.push_back(std::move(graph));
 }
 char obstacleFile[MAX_PATH];sprintf_s(obstacleFile,"%sCourseOverrides\\%08X.ai-obstacles.bin",root,hash);FILE* authored=nullptr;fopen_s(&authored,obstacleFile,"rb");
 if(authored){unsigned header[4]{};bool valid=fread(header,4,4,authored)==4&&header[0]==0x424F3257&&header[1]==1&&header[2]==hash&&header[3]<=256;candidate.obstacles.resize(valid?header[3]:0);
  for(auto& o:candidate.obstacles)if(fread(&o,4,9,authored)!=9||!std::isfinite(o.p[0])||!std::isfinite(o.p[1])||!std::isfinite(o.p[2])||o.halfWidth<=0||o.halfLength<=0||o.halfHeight<=0||o.halfWidth>50||o.halfLength>50||o.halfHeight>50){valid=false;break;}
  if(valid&&fgetc(authored)!=EOF)valid=false;fclose(authored);if(!valid){Log("MW_NEOAI_OBSTACLES_REFUSED event=%08X",hash);return false;}
 }
 neoCourse=std::move(candidate);
 // NeoAI deliberately plans against NativeWorld/collision.wmc and authored
 // event obstacles only. NativeProps/collision.bun contains smashable props
 // and must never become a steering or braking obstacle source.
 Log("MW_NEOAI_GRAPH event=%08X CP_legs=%u directed=1 validated_acyclic=1 authored_obstacles=%u destructible_props_avoided=0",hash,unsigned(neoCourse.legs.size()),unsigned(neoCourse.obstacles.size()));return true;
}
static const NeoRoad& NeoCommittedRoad(NeoProviderState& state,int leg){
 auto found=state.roads.find(leg);if(found!=state.roads.end())return found->second;
 NeoRoad road;const auto& graph=neoCourse.legs[leg];unsigned node=0,steps=0;
 auto append=[&](unsigned id,unsigned flags){auto p=graph.nodes[id].position;YellowRecoveryPoint point{{p.x,p.y,p.z},0};
  if(!road.points.empty()){const auto& b=road.points.back();point.station=b.station+std::sqrt((p.x-b.p[0])*(p.x-b.p[0])+(p.y-b.p[1])*(p.y-b.p[1])+(p.z-b.p[2])*(p.z-b.p[2]));}
  road.points.push_back(point);road.flags.push_back(flags);
 };
 if(state.mainFallbackLegs.count(leg)){
  for(const auto& source:yellowRecoveryLegs[leg]){YellowRecoveryPoint point=source;if(!road.points.empty()){const auto& b=road.points.back();point.station=b.station+std::sqrt((point.p[0]-b.p[0])*(point.p[0]-b.p[0])+(point.p[1]-b.p[1])*(point.p[1]-b.p[1])+(point.p[2]-b.p[2])*(point.p[2]-b.p[2]));}else point.station=0;road.points.push_back(point);road.flags.push_back(mwneo::Main);}
  Log("MW_NEOAI_MAIN_FALLBACK_ROAD key=%u CP=%d points=%u blocked_branch_abandoned=1",state.key,leg,unsigned(road.points.size()));
  return state.roads.emplace(leg,std::move(road)).first->second;
 }
 append(node,mwneo::Main);
 while(!graph.nodes[node].successors.empty()&&++steps<=graph.edges.size()){
  const auto& choices=graph.nodes[node].successors;
  unsigned mix=state.seed^(unsigned(leg)*0x9E3779B9u)^(node*0x85EBCA6Bu);mix^=mix>>16;mix*=0x7FEB352Du;mix^=mix>>15;
  const auto& edge=graph.edges[choices[mix%choices.size()]];
  if(choices.size()>1)Log("MW_NEOAI_BRANCH key=%u CP=%d node=%u choice=%u options=%u commit_until_merge=1",state.key,leg,node,edge.branch,unsigned(choices.size()));
  if(edge.branch)road.branched=true;node=edge.to;append(node,edge.flags);
 }
 Log("MW_NEOAI_COMMITTED_ROAD key=%u CP=%d points=%u length_m=%.3f directed_branch_selection=1",state.key,leg,unsigned(road.points.size()),road.points.empty()?0.f:road.points.back().station);
 return state.roads.emplace(leg,std::move(road)).first->second;
}
static unsigned NeoGuidance(const mwneo::Vehicle& v,mwneo::Guidance& g){
 if(!neoSettings.enabled||neoSettings.controller!=2||editorStock||!W2MW_IsWorldActiveV1()||!mwneo::Finite(v.position)||!mwneo::Finite(v.heading))return 0;
 double queryStart=Clock();
 RenderQueryTimer frameQuery;
 NeoPhaseTrace phaseTrace;collision.profileEnabled=renderWorkProfiling;const auto geometryBefore=collision.profile;
 CollisionWorld::RayQueryScope geometryCache(collision);
 unsigned hash=EditorRouteCourseHash();if(!hash||!NeoLoadCourse(hash))return 0;
 auto race=*reinterpret_cast<BYTE**>(0x91E000);if(!race)return 0;unsigned count=*reinterpret_cast<unsigned*>(race+0x1958);if(count>16)return 0;
 unsigned slot=16;for(unsigned i=0;i<count;++i)if(*reinterpret_cast<unsigned*>(race+0x18+i*0x194)==v.handle){slot=i;break;}if(slot==16)return 0;
 auto record=race+0x18+slot*0x194;int leg=*reinterpret_cast<int*>(record+0x2C);unsigned lap=*reinterpret_cast<unsigned*>(record+0x28);
 if(leg<0||unsigned(leg)>=neoCourse.legs.size()||record[0x21]||*reinterpret_cast<unsigned*>(record+0x1C))return 0;
 auto& state=neoProviders[slot];if(state.hash!=hash||state.key!=v.handle||state.race!=race||state.lap!=lap){state={};state.hash=hash;state.key=v.handle;state.race=race;state.lap=lap;state.seed=GetTickCount()^v.handle^(lap*1234567);}
 if(state.leg!=leg){state.leg=leg;state.respawnHistory={};state.recoveryAnchor={};state.station=0;state.line={};state.through.clear();state.grounded.clear();state.planned=0;state.reverseCache={};state.forwardCache={};state.escape={};for(auto it=state.roads.begin();it!=state.roads.end();)if(it->first<leg-1||it->first>leg+1)it=state.roads.erase(it);else ++it;}
 ULONGLONG now=GetTickCount64();
 // A committed shortcut can be geometrically valid yet blocked by fixed
 // construction scenery. After a real stationary blockage, abandon only the
 // current CP's branch and rebuild on its main road. Do not classify or wait
 // for smashable props here: they are intentionally absent from this planner.
 auto committedBeforeFallback=state.roads.find(leg);
 if(state.blockedSince&&now-state.blockedSince>=1200&&std::abs(v.speed)<2&&!state.mainFallbackLegs.count(leg)&&committedBeforeFallback!=state.roads.end()&&committedBeforeFallback->second.branched){
  float fallbackStation=0,best=1e30f;const auto& main=yellowRecoveryLegs[leg];
  for(unsigned i=1;i<main.size();++i){const auto& a=main[i-1];const auto& b=main[i];float dx=b.p[0]-a.p[0],dz=b.p[2]-a.p[2],n=dx*dx+dz*dz;if(n<.001f)continue;float t=std::clamp(((v.position.x-a.p[0])*dx+(v.position.z-a.p[2])*dz)/n,0.f,1.f);float y=a.p[1]+t*(b.p[1]-a.p[1]);if(fabs(v.position.y-y)>8)continue;float x=a.p[0]+t*dx,z=a.p[2]+t*dz,d=std::hypot(v.position.x-x,v.position.z-z);if(d<best){best=d;fallbackStation=a.station+t*(b.station-a.station);}}
  state.mainFallbackLegs.insert(leg);state.roads.erase(leg);state.through.clear();state.grounded.clear();state.line={};state.planned=0;state.escape={};state.recoveryAnchor={};state.station=best<80?fallbackStation:state.station;state.blockedSince=0;
  Log("MW_NEOAI_BRANCH_ABORT key=%u CP=%d reason=fixed_path_blocked fallback=main destructible_props_ignored=1",v.handle,leg);
 }
 const auto& committed=NeoCommittedRoad(state,leg);const auto& road=committed.points;if(road.size()<2)return 0;
 g={};g.status=1;g.event=hash;g.lap=lap;g.edge=leg;g.confidence=1;
 float error=0;bool projected=NeoProject(road,v,state.station,state.station,error);if(!projected){g.status=2;g.confidence=.2f;}
 g.progress=state.station;g.lateralError=error;
 if(state.through.empty()&&unsigned(leg+1)<neoCourse.legs.size()&&road.back().station-state.station<320)YellowCustomThroughCP(road,NeoCommittedRoad(state,leg+1).points,state.station,state.through);
 const auto& authoredTrajectory=state.through.empty()?road:state.through;float p[]={v.position.x,v.position.y,v.position.z},h[]={v.heading.x,v.heading.y,v.heading.z};
 const float geometricReference=state.recoveryAnchor.Reference(state.station);
 float geometricStation=geometricReference;
 // Match the ordinary progress projector's bounded forward window. A fast
 // contact/deceleration can leave progress lagging the physical car; a fixed
 // +16 m geometric window otherwise rejects that same committed road.
 bool geometricProjected=NeoProjectRoad(authoredTrajectory,{p[0],p[1],p[2]},geometricReference,geometricStation,40,state.recoveryAnchor.Active()?8.f:4.f,std::clamp(std::abs(v.speed)*.7f+20,40.f,90.f));
 // A collision/backoff can put the physical car farther behind the committed
 // station. Recover a local cursor on this same CP road; never rewind progress
 // or search a future overlapping loop. Ground support is still checked below.
 if(!geometricProjected&&v.recovery!=mwneo::Recovery::Normal)
  geometricProjected=NeoProjectRoad(authoredTrajectory,{p[0],p[1],p[2]},geometricReference,geometricStation,100,8,90);
 // Green curves carry interpolated authored heights, not sampled hill
 // elevations. A verified local road deck may correct that height error.
 if(!geometricProjected){
  float ahead=std::clamp(std::abs(v.speed)*.7f+20,40.f,90.f);
  geometricProjected=NeoProjectSupportedRoad(collision,state.grounded,{p[0],p[1],p[2]},geometricReference,geometricStation,ahead,&authoredTrajectory);
  if(!geometricProjected){auto measured=NeoGroundTrajectory(collision,authoredTrajectory,geometricReference,p,v.speed);
   if(NeoProjectSupportedRoad(collision,measured,{p[0],p[1],p[2]},geometricReference,geometricStation,ahead,&authoredTrajectory)){state.grounded=std::move(measured);geometricProjected=true;}
  }
  if(geometricProjected&&!projected){state.station=std::max(state.station,std::min(road.back().station,geometricStation));g.progress=state.station;}
 }
 if(geometricProjected)state.recoveryAnchor.Observe(geometricStation,state.station);
 YellowTrafficPoint traffic[128]{};unsigned trafficCount=0;
 // These are explicit editor volumes for indestructible supports. They never
 // come from NativeProps, so smashable boxes, signs and street furniture stay
 // legal contact-racing objects rather than causing avoidance or braking.
 for(unsigned i=0;i<neoCourse.obstacles.size()&&trafficCount<128;++i){const auto& source=neoCourse.obstacles[i];mwneo::Point delta{source.p[0]-p[0],source.p[1]-p[1],source.p[2]-p[2]};if(std::abs(delta.y)>source.halfHeight+3||mwneo::LengthXZ(delta)>mwneo::ObstacleHorizon(v.speed))continue;auto& obstacle=traffic[trafficCount++];memcpy(obstacle.p,source.p,12);memcpy(obstacle.heading,source.heading,12);obstacle.halfWidth=source.halfWidth;obstacle.halfLength=source.halfLength;obstacle.handle=0xF0000000u+i;}
 auto list=*reinterpret_cast<BYTE***>(0x92CD1C);unsigned vehicles=*reinterpret_cast<unsigned*>(0x92CD24);
 if(list&&vehicles<=128)for(unsigned i=0;i<vehicles&&trafficCount<128;++i){auto other=list[i];if(!other||*reinterpret_cast<unsigned*>(other)!=0x8AA828||*reinterpret_cast<unsigned*>(other-0x78)==v.handle)continue;
  NeoBodyMotion body;if(!NeoReadBody(other,body))continue;auto q=body.position;
  mwneo::Point delta{q[0]-p[0],q[1]-p[1],q[2]-p[2]};float distance=mwneo::LengthXZ(delta);
  if(!mwneo::Finite(delta)||std::abs(delta.y)>4||distance>mwneo::ObstacleHorizon(v.speed))continue;
  // A fast oncoming car is a closing obstacle, not a faster lead car.
  float speed=NeoVehicleForwardSpeed(other,v.heading);if(mwneo::DotXZ(delta,v.heading)>1&&speed>std::abs(v.speed)+5)continue;
  auto& obstacle=traffic[trafficCount++];memcpy(obstacle.p,q,12);memcpy(obstacle.heading,body.heading,12);memcpy(obstacle.velocity,body.velocity,12);obstacle.halfWidth=body.halfWidth;obstacle.halfLength=body.halfLength;obstacle.handle=*reinterpret_cast<unsigned*>(other-0x78);
  for(unsigned r=0;r<count;++r)if(*reinterpret_cast<unsigned*>(race+0x18+r*0x194)==obstacle.handle){obstacle.raceOpponent=true;break;}
 }
 phaseTrace.Mark(0);BeginYellowBarrierQuery({p[0],p[1],p[2]});static ULONGLONG nextBuild=0;
 const bool committedRecovery=state.escape.active&&v.recovery>=mwneo::Recovery::Reverse&&std::abs(v.speed)<5;
 if(!committedRecovery&&now>=nextBuild&&(!state.planned||now-state.planned>400)){
  LARGE_INTEGER a,b,f;QueryPerformanceFrequency(&f);QueryPerformanceCounter(&a);YellowRacingLine planned;
  // Authored map lines can lie below the actual road surface. Reproject the
  // local preview using the measured road-height offset, without changing X/Z
  // or topological progress. Narrow rays preserve the current stacked road.
  state.grounded=NeoGroundTrajectory(collision,authoredTrajectory,geometricStation,p,v.speed);
  const auto& trajectory=state.grounded;
  Vec3 laneOrigin{},laneAhead{};float preferred=0;
  if(YellowLineSample(trajectory,geometricStation,laneOrigin)&&YellowLineSample(trajectory,std::min(trajectory.back().station,geometricStation+4),laneAhead)){
   auto tangent=mwneo::UnitXZ({laneAhead.x-laneOrigin.x,laneAhead.y-laneOrigin.y,laneAhead.z-laneOrigin.z});
   preferred=NeoPreferredLane(slot,mwneo::CrossXZ(tangent,{p[0]-laneOrigin.x,p[1]-laneOrigin.y,p[2]-laneOrigin.z}));
  }
  if(YellowOptimizeLine(collision,trajectory,geometricStation,p,h,v.speed,v.halfWidth,preferred,&state.line,planned,traffic,trafficCount,true,v.speed,true,NeoLaneExtent,NeoInitialCurveLimit(v,neoSettings.profile),0.f,false,false)){
   NeoSmoothLine(collision,planned,v.halfWidth,traffic,trafficCount,true,v.speed,h,NeoInitialCurveLimit(v,neoSettings.profile),0.f);
   if(NeoCurveLine(collision,planned,v.halfWidth,traffic,trafficCount,true,v.speed,h,NeoInitialCurveLimit(v,neoSettings.profile)))++state.curveFits;else ++state.curveRejects;
   state.line=std::move(planned);
  }
  state.planned=now;nextBuild=GetTickCount64()+50;QueryPerformanceCounter(&b);state.buildMs=float(1000.0*(b.QuadPart-a.QuadPart)/f.QuadPart);
 }
 phaseTrace.Mark(1);const auto& trajectory=state.grounded.empty()?authoredTrajectory:state.grounded;
 // An expired plan must never veto a valid arc on the committed route. Select
 // and validate one geometry first, then use that same geometry for speed.
 YellowRacingLine referenceLine;referenceLine.points=trajectory;
 const YellowRacingLine* selectedLine=&referenceLine;
 float selectedCursor=geometricStation;
 Vec3 aim{};bool clear=false;YellowArcDiagnostic lastFailure{};unsigned failureMask=0,arcAttempts=0;bool selectedPlan=false;
 float selectedTrafficCost=1e30f,selectedScore=1e30f,selectedLook=0;
 bool originUnsupported=false;
 auto selectArc=[&](){
 for(const auto* candidate:{&state.line,&referenceLine}){
  float cursor=geometricStation;
  if(candidate->points.size()<2||!NeoProjectLine(*candidate,{p[0],p[1],p[2]},geometricStation,cursor)||cursor+6>candidate->points.back().station)continue;
  float look=std::min(mwneo::SteeringHorizon(v.speed,neoSettings.profile),candidate->points.back().station-cursor);
  const float wanted=mwneo::SteeringHorizon(v.speed,neoSettings.profile);
  for(;;){
   // Steering is recomputed every physics tick. Validate the upcoming
   // execution, not a fixed circle all the way to a distant preview point.
   // Otherwise S bends force preview down to six metres and cause weaving.
   // Fixed supports and median pillars need to be seen before the last-second
   // braking zone. Smashable props are in a separate collision domain, so
   // increasing this static-world horizon cannot make NeoAI avoid small props.
   float execution=std::clamp(std::abs(v.speed)*.75f,10.f,55.f);
   if(YellowLineSample(candidate->points,cursor+look,aim)&&NeoArcFeasible(v,neoSettings.profile,{aim.x,aim.y,aim.z})){
    YellowArcDiagnostic failure;++arcAttempts;
    if(YellowLineArc(collision,*candidate,cursor,p,h,aim,v.halfWidth,nullptr,0,v.speed,execution,&failure,candidate==&state.line?3.5f:NeoRouteTolerance,v.halfLength)){
     float risk=YellowArcTrafficCost(p,h,aim,v.speed,v.halfWidth,traffic,trafficCount),score=NeoArcPreference(look,wanted,candidate==&state.line,risk,12.f);
     if(score<selectedScore){clear=true;selectedLine=candidate;selectedCursor=cursor;selectedPlan=candidate==&state.line;selectedTrafficCost=risk;selectedScore=score;selectedLook=look;g.aim={aim.x,aim.y,aim.z};}
     if(risk==0&&look>=wanted-.01f){aim={g.aim.x,g.aim.y,g.aim.z};return;}
     break;
    }
    lastFailure=failure;failureMask|=1u<<failure.reason;
    // Every candidate shares this exact origin. Repeating its failed floor
    // ray dozens of times cannot find another supported steering arc.
    if(failure.reason==4){originUnsupported=true;return;}
   }
   if(look<=6)break;look=std::max(6.f,look-4);
  }
 }
 if(clear)aim={g.aim.x,g.aim.y,g.aim.z};
 };
 if(!committedRecovery)selectArc();phaseTrace.Mark(2);
 // A line built before the car moved can have a clear polyline but no safe
 // current steering arc. Replan at the actual pose before requesting a stop.
 if(!committedRecovery&&!clear&&!originUnsupported&&now>=nextBuild&&now-state.planned>=100){
  Vec3 origin{},ahead{};float preferred=0;
  if(YellowLineSample(trajectory,geometricStation,origin)&&YellowLineSample(trajectory,std::min(trajectory.back().station,geometricStation+4),ahead)){
   auto tangent=mwneo::UnitXZ({ahead.x-origin.x,ahead.y-origin.y,ahead.z-origin.z});preferred=NeoPreferredLane(slot,mwneo::CrossXZ(tangent,{p[0]-origin.x,p[1]-origin.y,p[2]-origin.z}));
  }
  YellowRacingLine replanned;
  if(YellowOptimizeLine(collision,trajectory,geometricStation,p,h,v.speed,v.halfWidth,preferred,nullptr,replanned,traffic,trafficCount,true,v.speed,true,NeoLaneExtent,NeoInitialCurveLimit(v,neoSettings.profile),0.f,false,false)){
   NeoSmoothLine(collision,replanned,v.halfWidth,traffic,trafficCount,true,v.speed,h,NeoInitialCurveLimit(v,neoSettings.profile),0.f);
   if(NeoCurveLine(collision,replanned,v.halfWidth,traffic,trafficCount,true,v.speed,h,NeoInitialCurveLimit(v,neoSettings.profile)))++state.curveFits;else ++state.curveRejects;
   state.line=std::move(replanned);selectArc();
  }
  state.planned=now;nextBuild=GetTickCount64()+50;
 }
 phaseTrace.Mark(3);
 // The drawn route is a direction reference. A safe nearby driving arc need
 // not aim at a point embedded in a wall or occupied by a lead vehicle.
 if(!committedRecovery&&!originUnsupported&&(!clear||selectedTrafficCost>0||selectedLook<mwneo::SteeringHorizon(v.speed,neoSettings.profile)*.55f)){
  const float look=std::clamp(mwneo::SteeringHorizon(v.speed,neoSettings.profile),10.f,50.f);
  float best=selectedScore;Vec3 chosen=aim;const YellowRacingLine* chosenLine=clear?selectedLine:nullptr;float chosenCursor=selectedCursor;
  struct ArcChoice {const YellowRacingLine* line;float cursor,score;Vec3 target;};
  std::array<ArcChoice,22> choices{};unsigned choiceCount=0;
  for(const auto* candidate:{&state.line,&referenceLine}){
   float cursor=geometricStation;if(candidate->points.size()<2||!NeoProjectLine(*candidate,{p[0],p[1],p[2]},geometricStation,cursor))continue;
   Vec3 desired{};if(!YellowLineSample(candidate->points,std::min(candidate->points.back().station,cursor+look),desired))continue;
   auto route=mwneo::UnitXZ({desired.x-p[0],0,desired.z-p[2]});float intended=std::atan2(mwneo::CrossXZ(v.heading,route),mwneo::DotXZ(v.heading,route));
   // A nearby road behind the car is not a valid shortcut entry. Keep the
   // free corridor directed toward this committed CP/branch.
   if(mwneo::DotXZ(mwneo::UnitXZ(v.heading),route)<.15f)continue;
   for(float angle:{0.f,-.08f,.08f,-.16f,.16f,-.24f,.24f,-.36f,.36f,-.5f,.5f}){
    auto forward=mwneo::UnitXZ(v.heading);float c=std::cos(angle),s=std::sin(angle);Vec3 target{p[0]+look*(forward.x*c-forward.z*s),desired.y,p[2]+look*(forward.z*c+forward.x*s)};
    if(mwneo::DotXZ(route,{forward.x*c-forward.z*s,0,forward.z*c+forward.x*s})<.2f)continue;
    float risk=YellowArcTrafficCost(p,h,target,v.speed,v.halfWidth,traffic,trafficCount);
    float score=risk+20*std::abs(angle-intended)+4*std::abs(angle)+(candidate==&referenceLine?1.f:0);
    if(score<best)choices[choiceCount++]={candidate,cursor,score,target};
   }
  }
  // Rank inexpensive dynamic predictions first. Once the best supported
  // candidate passes the complete body sweep, lower-ranked ones cannot win.
  std::stable_sort(choices.begin(),choices.begin()+choiceCount,[](const auto& a,const auto& b){return a.score<b.score;});
  for(unsigned i=0;i<choiceCount;++i){const auto& option=choices[i];YellowArcDiagnostic failure;++arcAttempts;
   if(!NeoArcFeasible(v,neoSettings.profile,{option.target.x,option.target.y,option.target.z}))continue;
   if(!YellowLineArc(collision,*option.line,option.cursor,p,h,option.target,v.halfWidth,nullptr,0,v.speed,std::clamp(std::abs(v.speed)*.75f,10.f,55.f),&failure,option.line==&state.line?5.f:NeoRouteTolerance,v.halfLength)){lastFailure=failure;failureMask|=1u<<failure.reason;continue;}
   best=option.score;chosen=option.target;chosenLine=option.line;chosenCursor=option.cursor;break;
  }
  if(chosenLine){clear=true;aim=chosen;selectedLine=chosenLine;selectedCursor=chosenCursor;selectedPlan=chosenLine==&state.line;}
 }
 // Collision floor rays can briefly miss at streaming seams or while a fast
 // car is airborne.  If route projection is still close and a full arc was
 // recently verified, retain route-directed acceleration for that short gap
 // instead of issuing an unexplained full brake on an otherwise clear road.
 // A persistent miss still becomes blocked and enters normal recovery.
 bool unsupportedCruise=false;
 if(clear){state.lastClearAt=now;}
 else {
  const bool transientSupportGap=originUnsupported||lastFailure.reason==5||lastFailure.reason==8||(arcAttempts==0&&geometricProjected);
  const bool closeProjection=geometricProjected&&(!projected||error<12);
  if(transientSupportGap&&closeProjection&&std::abs(v.speed)>15&&state.lastClearAt&&now-state.lastClearAt<=750){
  Vec3 referenceAim{};float look=std::clamp(mwneo::SteeringHorizon(v.speed,neoSettings.profile),12.f,32.f);
  if(YellowLineSample(trajectory,std::min(trajectory.back().station,geometricStation+look),referenceAim)){
   selectedLine=&referenceLine;selectedCursor=geometricStation;aim=referenceAim;unsupportedCruise=true;
  }
  }
 }
 phaseTrace.Mark(4);auto sample=[&](float station,Vec3& point){return NeoPreviewPoint(*selectedLine,trajectory,station,point);};
 // A clear instantaneous steering arc is not proof that the car can follow
 // the next road bend. Runs 75-77 increased recovery demand; retain the
 // road-curvature envelope until an execution rollout proves the override.
 float checkedPrefix=0;
 float end=std::min(trajectory.back().station,selectedCursor+mwneo::SpeedHorizon(v.speed)),distanceAlong=0;
 // A truncated lattice is a checked cul-de-sac, not a lane that can be
 // extrapolated indefinitely. Replan as speed drops before its last point.
 bool planEnd=selectedPlan&&selectedLine->truncated;
 if(planEnd)end=std::min(end,selectedLine->points.back().station);
 Vec3 previous{};
 for(float s=selectedCursor;g.count<mwneo::MaxSamples;s=std::min(s+6,end)){
  Vec3 point;if(!sample(s,point))break;if(g.count)distanceAlong+=std::hypot(point.x-previous.x,point.z-previous.z);previous=point;
  auto& out=g.samples[g.count++];out.position={point.x,point.y,point.z};out.distance=distanceAlong;out.widthLeft=out.widthRight=5;
  out.roadCurvature=NeoDrivingCurvature(*selectedLine,trajectory,s);
  if(planEnd&&s>=selectedLine->points.back().station-.001f)out.flags|=mwneo::PlanEnd;
  if(out.roadCurvature>=0&&out.roadCurvature<.006f)out.flags|=mwneo::LocalCorrection;
  if(s>=end)break;
 }
 if(g.count<2)return 0;
 g.forward=mwneo::UnitXZ(mwneo::Sub(g.samples[1].position,g.samples[0].position));
 if(!clear&&!unsupportedCruise){g.status=2;aim={p[0]+h[0]*10,p[1],p[2]+h[2]*10};}
 else if(geometricProjected){g.status=1;g.confidence=1;}
 if(g.status==2){if(!state.blockedSince)state.blockedSince=now;}else state.blockedSince=0;
 g.aim={aim.x,aim.y,aim.z};
 // Wall clearance reserve or shallow side contact must not become a speed
 // limit for the small steering correction away from that wall. A frontal
 // obstruction still fails the contact-aware corridor and remains blocked;
 // the actual road curvature envelope remains active in PlanSpeed.
 if(clear){
  float distance=std::clamp(std::abs(v.speed)*.2f,4.f,12.f);
  Vec3 origin{p[0],p[1],p[2]},ahead{p[0]+h[0]*distance,p[1],p[2]+h[2]*distance};
  float width=std::clamp(v.halfWidth,.8f,1.5f)+.35f;
  if(!YellowWallCorridor(collision,origin,ahead,width)&&YellowWallCorridor(collision,origin,ahead,width,true))g.predictiveAvoidance|=2;
 }
 // A predicted contact on our present heading activates steering avoidance,
 // not a speed cap based on the passing lane's temporary lateral curvature.
 if(clear&&mwneo::DotXZ(mwneo::UnitXZ(v.heading),g.forward)>.3f){
  auto forward=mwneo::UnitXZ(v.heading);float horizon=std::clamp(std::abs(v.speed)*1.4f+12,18.f,100.f);
  Vec3 origin{p[0],p[1],p[2]},end{p[0]+forward.x*horizon,p[1],p[2]+forward.z*horizon};
  for(unsigned i=0;i<trafficCount;++i)if(!YellowPredictedTrafficClear(origin,end,traffic[i],v.halfWidth+.35f,0,YellowTrafficArrival(horizon,v.speed))){g.predictiveAvoidance|=1;break;}
 }
 // Moving vehicles constrain longitudinal spacing only if their projected
 // body intersects our selected trajectory. In contact racing this identifies
 // a jam for the one-second push/recovery timer, never a cruising speed cap.
 if(list&&vehicles<=128)for(unsigned i=0;i<vehicles;++i){auto other=list[i];if(!other||*reinterpret_cast<unsigned*>(other)!=0x8AA828||*reinterpret_cast<unsigned*>(other-0x78)==v.handle)continue;
  NeoBodyMotion body;if(!NeoReadBody(other,body))continue;auto q=body.position;
  mwneo::Point relative{q[0]-p[0],q[1]-p[1],q[2]-p[2]};float along=mwneo::DotXZ(relative,mwneo::UnitXZ(v.heading));
  if(fabs(relative.y)<3&&along>-(v.halfLength+.5f)&&along<v.halfLength+body.halfLength+1&&fabs(mwneo::CrossXZ(mwneo::UnitXZ(v.heading),relative))<v.halfWidth+body.halfWidth+.5f){
   g.obstacleDistance=std::min(g.obstacleDistance,std::max(0.f,along));g.leadVehicle=mwneo::RaceTrafficPush;g.leadSpeed=std::max(0.f,mwneo::DotXZ({body.velocity[0],body.velocity[1],body.velocity[2]},mwneo::UnitXZ(v.heading)));
  }
  for(unsigned j=1;j<g.count;++j){auto a=g.samples[j-1].position,b=g.samples[j].position;auto d=mwneo::Sub(b,a);float n=mwneo::DotXZ(d,d);if(n<.001f)continue;
   mwneo::Point car{q[0],q[1],q[2]};float t=std::clamp(mwneo::DotXZ(mwneo::Sub(car,a),d)/n,0.f,1.f);mwneo::Point nearest{a.x+t*d.x,a.y+t*d.y,a.z+t*d.z};
   float core=std::max(0.f,body.halfLength-body.halfWidth);
   if(std::abs(car.y-nearest.y)>3||YellowSegmentDistance(a.x,a.z,b.x,b.z,q[0]-body.heading[0]*core,q[2]-body.heading[2]*core,q[0]+body.heading[0]*core,q[2]+body.heading[2]*core)>v.halfWidth+body.halfWidth)continue;
   float distance=g.samples[j-1].distance+t*(g.samples[j].distance-g.samples[j-1].distance);if(distance<2||distance>=g.obstacleDistance)continue;
   float speed=mwneo::DotXZ({body.velocity[0],body.velocity[1],body.velocity[2]},mwneo::UnitXZ(d));g.obstacleDistance=distance;g.leadSpeed=std::max(0.f,speed);g.leadVehicle=mwneo::RaceTrafficPush;
  }
 }
 phaseTrace.Mark(5);
 // A wall eight metres away must not veto a shorter, usable backoff.
 // Reserve rear body length and braking clearance in the driver's target.
 for(float distance:{8.f,6.f,4.f,3.f}){
  Vec3 rear{p[0]-h[0]*distance,p[1],p[2]-h[2]*distance};
  if(YellowLineSupported(collision,{p[0],p[1],p[2]},rear,std::clamp(v.halfWidth,.8f,1.5f)+.35f,.5f,true)){g.rearDistance=distance;break;}
 }
 // Traffic contact is allowed during backoff too. Only static walls and
 // missing road support veto reversing; nearby racers cannot freeze a jam.
 g.rearClear=g.rearDistance>=3;
 phaseTrace.Mark(6);bool contactJam=g.leadVehicle==mwneo::RaceTrafficPush&&g.obstacleDistance<12;
 // A timed-out forward escape starts a fresh recovery. Reusing its already
 // completed reverse distance would immediately cancel the next backoff.
 if(state.escape.Expired(v.recovery))state.escape.active=false;
 if(state.escape.active&&state.escape.previous==mwneo::Recovery::Reverse&&v.recovery!=mwneo::Recovery::Reverse)state.escape.forwardOrigin=v.position;
 if(!originUnsupported&&(g.status==2||v.recovery==mwneo::Recovery::Reverse||contactJam)&&std::abs(v.speed)<5){
  if(!state.escape.active){
  auto reverse=NeoCachedManeuver(state.reverseCache,now,collision,v,neoSettings.profile,trajectory,geometricStation,g.forward,true,g.leadVehicle==mwneo::RaceTrafficPush);
  if(!state.escape.active&&reverse.forwardDistance>0&&v.recovery<=mwneo::Recovery::Reverse){
   state.escape.active=true;state.escape.origin=v.position;state.escape.backSteering=reverse.steering;state.escape.backDistance=reverse.distance;
   state.escape.forwardSteering=reverse.forwardSteering;state.escape.forwardDistance=reverse.forwardDistance;
   Log("MW_NEOAI_ESCAPE_COMMIT key=%u CP=%d back_steering=%.3f back_distance=%.2f forward_steering=%.3f forward_distance=%.2f checked_net_advance=1",v.handle,leg,reverse.steering,reverse.distance,reverse.forwardSteering,reverse.forwardDistance);
  }
  if(reverse.clear){g.rearClear=1;g.rearDistance=reverse.distance+2.8f;g.reverseSteering=reverse.steering;}
  if(g.status==2||contactJam){auto forward=NeoCachedManeuver(state.forwardCache,now,collision,v,neoSettings.profile,trajectory,geometricStation,g.forward,false);
   if(forward.clear){g.maneuverSteering=forward.steering;g.maneuverSpeed=2.5f;}
  }
  }
  if(state.escape.active&&v.recovery<=mwneo::Recovery::Reverse){
   float remaining=state.escape.backDistance-mwneo::Distance(v.position,state.escape.origin);Vec3 end;mwneo::Point heading;
   if(remaining>.15f&&NeoManeuverSweep(collision,v,neoSettings.profile,state.escape.backSteering,true,remaining,nullptr,0,end,heading)&&NeoManeuverLateral(trajectory,geometricStation,end)<=NeoRouteTolerance){
    g.rearClear=1;g.rearDistance=remaining+2.8f;g.reverseSteering=state.escape.backSteering;
   }else if(v.recovery==mwneo::Recovery::Reverse){g.rearClear=0;}
  }
  if(state.escape.active&&(v.recovery==mwneo::Recovery::Realign||v.recovery==mwneo::Recovery::Rejoin)&&(g.status==2||contactJam)){
   float remaining=state.escape.forwardDistance-mwneo::Distance(v.position,state.escape.forwardOrigin);Vec3 end;mwneo::Point heading;
   if(remaining>.5f&&NeoManeuverSweep(collision,v,neoSettings.profile,state.escape.forwardSteering,false,std::min(4.f,remaining),nullptr,0,end,heading)&&NeoManeuverLateral(trajectory,geometricStation,end)<=NeoRouteTolerance){
    g.maneuverSteering=state.escape.forwardSteering;g.maneuverSpeed=2.5f;
   }else state.escape.active=false;
  }
 }
 phaseTrace.Mark(7);state.escape.previous=v.recovery;
 if(now>=state.logged){state.logged=now+1000;Log("MW_NEOAI_GUIDANCE key=%u event=%08X CP=%d progress=%.2f lateral=%.2f status=%u samples=%u plan_ms=%.3f aim=%.2f,%.2f,%.2f projection=%u geometric_station=%.2f selected_station=%.2f clear=%u unsupported_grace=%u selected_plan=%u plan_points=%u plan_age_ms=%llu traffic=%u arc_attempts=%u reject_mask=%u last_reject=%u reject_at=%.2f,%.2f,%.2f reject_distance=%.2f reject_deviation=%.2f checked_prefix=%.2f curve_fits=%u curve_rejects=%u",v.handle,hash,leg,g.progress,error,g.status,g.count,state.buildMs,aim.x,aim.y,aim.z,unsigned(projected),geometricStation,selectedCursor,unsigned(clear),unsigned(unsupportedCruise),unsigned(selectedPlan),unsigned(state.line.points.size()),now-state.planned,trafficCount,arcAttempts,failureMask,lastFailure.reason,lastFailure.position.x,lastFailure.position.y,lastFailure.position.z,lastFailure.distance,lastFailure.deviation,checkedPrefix,state.curveFits,state.curveRejects);}
 double queryMs=Clock()-queryStart;
 if(renderWorkProfiling&&queryMs>3){const auto& c=collision.profile;const auto& b=geometryBefore;Log("MW_NEOAI_QUERY_PHASE key=%u total_ms=%.3f prepare_ms=%.3f plan_ms=%.3f arc_ms=%.3f replan_ms=%.3f fallback_ms=%.3f preview_ms=%.3f rear_ms=%.3f recovery_ms=%.3f ray_lookups=%u ray_hits=%u ray_fallbacks=%u ray_probes=%u triangle_tests=%u box_queries=%u",v.handle,queryMs,phaseTrace.ms[0],phaseTrace.ms[1],phaseTrace.ms[2],phaseTrace.ms[3],phaseTrace.ms[4],phaseTrace.ms[5],phaseTrace.ms[6],phaseTrace.ms[7],c.lookups-b.lookups,c.hits-b.hits,c.fallbacks-b.fallbacks,c.probes-b.probes,c.triangles-b.triangles,c.boxes-b.boxes);}
 state.queryTotal+=queryMs;state.queryMax=std::max(state.queryMax,queryMs);++state.queryCount;
 if(state.logged==now+1000){Log("MW_NEOAI_PERF key=%u query_ms=%.3f mean_ms=%.3f max_ms=%.3f calls=%u",v.handle,queryMs,state.queryTotal/state.queryCount,state.queryMax,state.queryCount);state.queryTotal=state.queryMax=0;state.queryCount=0;}
 if((g.status==2||(g.leadVehicle==mwneo::RaceTrafficPush&&std::abs(v.speed)<1))&&neoSettings.testMode&&neoSettings.telemetry&&now>=state.snapshotAt){
  state.snapshotAt=now+5000;
  for(const auto& q:trajectory)Log("MW_NEOAI_BLOCK_PATH key=%u time=%llu type=reference station=%.6f position=%.6f,%.6f,%.6f",v.handle,now,q.station,q.p[0],q.p[1],q.p[2]);
  for(const auto& q:state.line.points)Log("MW_NEOAI_BLOCK_PATH key=%u time=%llu type=plan station=%.6f position=%.6f,%.6f,%.6f",v.handle,now,q.station,q.p[0],q.p[1],q.p[2]);
  Log("MW_NEOAI_BLOCK_SNAPSHOT key=%u time=%llu CP=%d station=%.6f speed=%.6f position=%.6f,%.6f,%.6f heading=%.6f,%.6f,%.6f half_width=%.6f half_length=%.6f steering=%.6f steering_gain=%.6f",v.handle,now,leg,geometricStation,v.speed,p[0],p[1],p[2],h[0],h[1],h[2],v.halfWidth,v.halfLength,v.steering,v.steeringGain);
  for(unsigned i=0;i<trafficCount;++i){const auto& t=traffic[i];Log("MW_NEOAI_BLOCK_TRAFFIC key=%u time=%llu other=%u position=%.6f,%.6f,%.6f heading=%.6f,%.6f,%.6f velocity=%.6f,%.6f,%.6f half_width=%.6f half_length=%.6f",v.handle,now,t.handle,t.p[0],t.p[1],t.p[2],t.heading[0],t.heading[1],t.heading[2],t.velocity[0],t.velocity[1],t.velocity[2],t.halfWidth,t.halfLength);}
  for(const auto& wall:YellowBarrierSnapshot())if(YellowSegmentDistance(p[0],p[2],p[0],p[2],wall.first.x,wall.first.z,wall.second.x,wall.second.z)<20)Log("MW_NEOAI_BLOCK_WALL key=%u time=%llu a=%.6f,%.6f,%.6f b=%.6f,%.6f,%.6f",v.handle,now,wall.first.x,wall.first.y,wall.first.z,wall.second.x,wall.second.y,wall.second.z);
 }
 return g.status;
}
#include "NeoRespawn.h"
#pragma comment(linker,"/EXPORT:W2MW_NeoGuidanceV1=_W2MW_NeoGuidanceV1")
extern "C" __declspec(dllexport) unsigned __cdecl W2MW_NeoGuidanceV1(const mwneo::Vehicle* v,mwneo::Guidance* g){
 if(!v||!g||v->size!=sizeof(*v)||v->version!=mwneo::AbiVersion||g->size!=sizeof(*g)||g->version!=mwneo::AbiVersion)return 0;
 __try{return NeoGuidance(*v,*g);}__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
