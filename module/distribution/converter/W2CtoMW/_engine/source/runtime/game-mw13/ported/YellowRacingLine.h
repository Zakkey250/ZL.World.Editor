#pragma once
#include "YellowClearAim.h"
// A bounded rolling lattice over the already committed CP/branch. Stations
// only increase: this planner cannot choose a different road or shortcut.
struct YellowGatePassage {Vec3 center{},normal{};float halfWidth=0,halfHeight=0,bodyReserve=0;bool active=false;float beginStation=-1e30f,endStation=1e30f;};
static bool YellowGateEdgeClear(const YellowGatePassage& gate,Vec3 a,Vec3 b,float endStation=1e30f,float startStation=-1e30f){
 if(!gate.active||endStation<gate.beginStation)return true;
 if(startStation>gate.endStation)return true;
 // Only the actual approach belongs to this gate. A lattice edge can begin
 // before that suffix or preview well into the next CP leg; trim its tested
 // geometry instead of forcing both unrelated portions into this aperture.
 if(startStation>-1e29f&&endStation<1e29f&&endStation>startStation){
  const Vec3 from=a,to=b;float lo=std::clamp((gate.beginStation-startStation)/(endStation-startStation),0.f,1.f);
  float hi=std::clamp((gate.endStation-startStation)/(endStation-startStation),0.f,1.f);
  if(lo>hi)return true;
  a={from.x+(to.x-from.x)*lo,from.y+(to.y-from.y)*lo,from.z+(to.z-from.z)*lo};
  b={from.x+(to.x-from.x)*hi,from.y+(to.y-from.y)*hi,from.z+(to.z-from.z)*hi};
 }
 float dx=b.x-a.x,dz=b.z-a.z,length=dx*dx+dz*dz,t=length>.001f?std::clamp(((gate.center.x-a.x)*dx+(gate.center.z-a.z)*dz)/length,0.f,1.f):0;
 // A checkpoint is a finite trigger, not an infinite plane across nearby
 // streets. A circuit can cross the finish plane on another part of its
 // final leg (or another road deck) before its actual finish approach.
 // Reserve a local steering envelope around the trigger; retain the strict
 // aperture check below for near misses and the real gate crossing.
 Vec3 nearest{a.x+t*dx,a.y+t*(b.y-a.y),a.z+t*dz};
 float lateral=-(nearest.x-gate.center.x)*gate.normal.z+(nearest.z-gate.center.z)*gate.normal.x;
 if(fabs(lateral)>gate.halfWidth+gate.bodyReserve+18.f||
    fabs(nearest.y-gate.center.y)>gate.halfHeight+8.f)return true;
 auto along=[&](Vec3 p){return (p.x-gate.center.x)*gate.normal.x+(p.z-gate.center.z)*gate.normal.z;};
 auto inside=[&](Vec3 p){float lateral=-(p.x-gate.center.x)*gate.normal.z+(p.z-gate.center.z)*gate.normal.x;return fabs(lateral)<=std::max(0.f,gate.halfWidth-gate.bodyReserve)&&fabs(p.y-gate.center.y)<=gate.halfHeight;};
 float first=along(a),last=along(b);
 // Keep the approach inside the real gate, then check the exact crossing.
 // This constrains geometry only; it never changes native CP/lap state.
 if(fabs(last)<18&&!inside(b))return false;
 if(first*last<=0&&fabs(last-first)>.0001f){float t=first/(first-last);return inside({a.x+t*(b.x-a.x),a.y+t*(b.y-a.y),a.z+t*(b.z-a.z)});}
 return true;
}
struct YellowRacingLine {
 std::vector<YellowRecoveryPoint> points;
 unsigned edgeChecks=0;
 bool truncated=false; // Next lattice layer has no supported continuation.
 YellowGatePassage passage{};
};
static bool YellowGateLineClear(const YellowRacingLine& line){for(unsigned i=1;i<line.points.size();++i){auto a=line.points[i-1].p,b=line.points[i].p;if(!YellowGateEdgeClear(line.passage,{a[0],a[1],a[2]},{b[0],b[1],b[2]},line.points[i].station,line.points[i-1].station))return false;}return true;}
static bool YellowLineSample(const std::vector<YellowRecoveryPoint>& road,float station,Vec3& p){
 if(road.size()<2||station<road.front().station||station>road.back().station)return false;
 // Authored roads and planned lines have nondecreasing stations. Start at
 // the same first eligible segment without scanning the travelled prefix.
 auto first=std::lower_bound(road.begin()+1,road.end(),station,[](const YellowRecoveryPoint& p,float s){return p.station<s;});
 for(unsigned i=unsigned(first-road.begin());i<road.size();++i){const auto& a=road[i-1];const auto& b=road[i];
  float span=b.station-a.station;if(span<.001f)continue;float t=std::clamp((station-a.station)/span,0.f,1.f);
  p={a.p[0]+t*(b.p[0]-a.p[0]),a.p[1]+t*(b.p[1]-a.p[1]),a.p[2]+t*(b.p[2]-a.p[2])};return true;
 }return false;
}
static bool YellowLineSupported(const CollisionWorld& world,Vec3 from,Vec3 to,float width,float clearance,bool allowExistingContact=false,unsigned* failure=nullptr,float padding=.2f){
 if(failure)*failure=0;
 float dx=to.x-from.x,dz=to.z-from.z,length=mwel_math::Hypot(dx,dz);if(length<.1f)return false;
 if(!YellowWallCorridor(world,from,to,width,allowExistingContact,padding)){if(failure)*failure=1;return false;}
 const unsigned steps=unsigned(std::ceil(length/3.f));float nx=-dz/length,nz=dx/length;
 for(unsigned i=1;i<=steps;++i){float t=float(i)/steps;
  for(float side:{-width,0.f,width}){Vec3 p{from.x+dx*t+nx*side,from.y+(to.y-from.y)*t,from.z+dz*t+nz*side},surface;
   if(!YellowAimGround(world,p,p.y,clearance,surface)){if(failure)*failure=2;return false;}
  }
 }return true;
}
// Soft preference only: a narrow valid road remains usable. Give the rolling
// line room for the actual body/steering arc before reaching a wall or post.
static bool YellowLaneReserve(const CollisionWorld& world,Vec3 point,float hx,float hz,float width,float reserve){
 return YellowWallCorridor(world,{point.x-hx*3,point.y,point.z-hz*3},
                           {point.x+hx*3,point.y,point.z+hz*3},width+reserve);
}
static bool YellowOptimizeLine(const CollisionWorld& world,const std::vector<YellowRecoveryPoint>& road,float station,
 const float* position,const float* heading,float speed,float halfWidth,float preferred,const YellowRacingLine* previous,YellowRacingLine& out,
 const YellowTrafficPoint* traffic=nullptr,unsigned trafficCount=0,bool acceptPartial=false,float trafficSpeed=0,bool softTraffic=false,float laneExtent=21.f,float initialCurveLimit=0,float wallReserve=0,bool smoothTurns=false,bool anticipateTurns=false,const YellowGatePassage* passage=nullptr){
 out={};if(world.nodes.empty()||road.size()<2||!std::isfinite(station)||station<0||station>=road.back().station)return false;
 if(passage)out.passage=*passage;
 Vec3 from{position[0],position[1],position[2]};RayHit ground;
 if(!world.Ray({from.x,from.y+1,from.z},{from.x,from.y-3,from.z},ground,true))return false;
 const float clearance=std::clamp(from.y-ground.point.y,.15f,1.f),width=std::clamp(halfWidth,.8f,3.5f)+.35f;
 const float end=std::min(road.back().station,station+(smoothTurns?std::clamp(fabs(speed)*3.f+64,128.f,240.f):std::clamp(fabs(speed)*2.f+48,96.f,160.f)));
 constexpr unsigned lanes=22,maxLayers=32;
 const unsigned layerLimit=smoothTurns?maxLayers:22;
 // Retain every coarse lane and the current lane. NeoAI also needs sub-metre
 // offsets: at speed, a 3 m grid can reject all first edges even though a
 // small, physically reachable steering correction is clear.
 const unsigned activeLanes=initialCurveLimit>0?lanes:16;
 struct Node {Vec3 p{};float cost=1e30f,hx=0,hz=0,step=0;int parent=-1;bool supported=false;};
 std::array<std::array<Node,lanes>,maxLayers> grid{};std::array<float,maxLayers> stations{};
 auto& root=grid[0][0];root.p=from;root.cost=0;root.supported=true;
 float hn=mwel_math::Hypot(heading[0],heading[2]);if(hn<.01f)return false;root.hx=heading[0]/hn;root.hz=heading[2]/hn;
 stations[0]=station;unsigned layers=1;
 float first=std::floor(station/8.f)*8+8;if(first<station+5)first+=8;
 for(float s=std::min(first,end);layers<layerLimit;s=std::min(s+8,end)){
  Vec3 center,a,b;if(!YellowLineSample(road,s,center)||!YellowLineSample(road,std::max(0.f,s-4),a)||!YellowLineSample(road,std::min(road.back().station,s+4),b))return false;
  float dx=b.x-a.x,dz=b.z-a.z,n=mwel_math::Hypot(dx,dz);if(n<.1f)return false;float nx=-dz/n,nz=dx/n;
  Vec3 old;bool haveOld=previous&&YellowLineSample(previous->points,s,old);bool reachable=false;
  const float extent=std::clamp(laneExtent,21.f,42.f);
  const float low=std::max(-extent,std::min(-21.f,preferred-12.f)),high=std::min(extent,std::max(21.f,preferred+12.f));
  // Preserve a sub-metre refinement around the previous WORLD-space line at
  // each station, rather than one lateral offset copied through every bend.
  float fineLane=smoothTurns&&haveOld?std::clamp((old.x-center.x)*nx+(old.z-center.z)*nz,-extent,extent):preferred;
  for(unsigned j=0;j<activeLanes;++j){auto& node=grid[layers][j];float side=j<15?low+j*(high-low)/14.f:std::clamp(fineLane,-extent,extent);
   if(j>=16){constexpr float fine[]={-.375f,.375f,-.75f,.75f,-1.5f,1.5f};side=std::clamp(fineLane+fine[j-16],-extent,extent);}
   Vec3 candidate{center.x+nx*side,center.y,center.z+nz*side};
   if(!YellowAimGround(world,candidate,center.y,clearance,node.p))continue;
   node.supported=true;
   float wallPenalty=wallReserve>0&&!YellowLaneReserve(world,node.p,dx/n,dz/n,width,wallReserve)?18.f:0;
   struct Edge {float cost,hx,hz,length;unsigned parent;};std::array<Edge,lanes> edges{};unsigned edgeCount=0;
   for(unsigned k=0;k<(layers==1?1:activeLanes);++k){const auto& parent=grid[layers-1][k];if(parent.cost>=1e29f)continue;
    float ex=node.p.x-parent.p.x,ez=node.p.z-parent.p.z,length=mwel_math::Hypot(ex,ez),advance=s-stations[layers-1];
    if(length<.1f||length>advance*1.7f+2)continue;
    float hx=ex/length,hz=ez/length,alignment=parent.hx*hx+parent.hz*hz;
    // A badly oriented stationary grid may need a turn; at speed no reverse edge.
    if(alignment<.1f&&!(layers==1&&fabs(speed)<2))continue;
    // NeoAI supplies its measured steering envelope. Do not choose a first
    // edge that its own actuator feasibility check will immediately reject.
    // Legacy callers retain their existing policy through the zero default.
    if(layers==1&&initialCurveLimit>0&&2*fabs(parent.hx*ez-parent.hz*ex)/(length*length)>initialCurveLimit+.0001f)continue;
    // A feasible first edge followed by an impossible last-second lane jump
    // is not a viable avoidance plan. Bound the heading change throughout
    // the near execution window, so a post prompts a lateral move upstream.
    // Farther true road corners retain their distance-aware speed preview.
    if(anticipateTurns&&layers>1&&initialCurveLimit>0&&s-station<=std::clamp(fabs(speed)*.75f,24.f,70.f)){
     float bend=std::sqrt(std::max(0.f,2.f*(1.f-alignment)))/std::max(.1f,(parent.step+length)*.5f);
     if(bend>initialCurveLimit*1.1f+.0001f)continue;
    }
    float continuity=haveOld?std::min(100.f,(node.p.x-old.x)*(node.p.x-old.x)+(node.p.z-old.z)*(node.p.z-old.z)):0;
    // A wide supported road need not run parallel to an authored map line.
    // Keep world-space continuity, with only a weak initial lane preference.
    float laneWeight=smoothTurns?.002f:.03f;
    float cost=parent.cost+wallPenalty+120*(1-alignment)+laneWeight*(side-preferred)*(side-preferred)+.2f*continuity+.5f*std::max(0.f,length-advance);
    // A rolling plan must start a lateral move before the last few metres.
    // Penalizing heading angle alone treats a sharp 8 m kink like a broad
    // bend. NeoAI's measured envelope supplies a distance-normalized soft
    // curvature cost throughout the preview. A tight but necessary road is
    // still eligible: speed planning, not this preference, handles its brake.
    if(smoothTurns&&initialCurveLimit>0){
     float bend=std::sqrt(std::max(0.f,2.f*(1.f-alignment)))/length;
     float ratio=bend/std::max(initialCurveLimit,.001f);
     cost+=8.f*std::min(ratio*ratio,64.f);
    }
    if(softTraffic&&trafficCount){const auto& origin=parent.p;
     float begin=YellowTrafficArrival(stations[layers-1]-station,trafficSpeed),end=YellowTrafficArrival(s-station,trafficSpeed);
     for(unsigned t=0;t<trafficCount;++t)if(!YellowPredictedTrafficClear(origin,node.p,traffic[t],width+.25f,begin,end))cost+=YellowTrafficPenalty(traffic[t]);
    }
    if(cost>=1e29f)continue;
    edges[edgeCount++]={cost,hx,hz,length,k};
   }
   std::sort(edges.begin(),edges.begin()+edgeCount,[](const Edge& a,const Edge& b){return a.cost<b.cost;});
   for(unsigned k=0;k<edgeCount;++k){const auto& edge=edges[k];
    ++out.edgeChecks;if(!YellowGateEdgeClear(out.passage,grid[layers-1][edge.parent].p,node.p,s,stations[layers-1])||!YellowLineSupported(world,grid[layers-1][edge.parent].p,node.p,width,clearance,layers==1))continue;
    const auto& origin=grid[layers-1][edge.parent].p;float a[]={origin.x,origin.y,origin.z},b[]={node.p.x,node.p.y,node.p.z};
    float arrival=trafficSpeed>0?std::min(2.5f,(s-station)/std::max(4.f,trafficSpeed)):0;
    if(!softTraffic&&trafficCount&&!YellowTrafficCorridor(a,b,traffic,trafficCount,width,arrival))continue;
    node.cost=edge.cost;node.parent=int(edge.parent);node.hx=edge.hx;node.hz=edge.hz;node.step=edge.length;reachable=true;break;
   }
  }
  if(!reachable){if(acceptPartial){out.truncated=true;break;}return false;}stations[layers++]=s;if(s>=end)break;
 }
 if(layers<3||stations[layers-1]-station<16)return false;
 int selected=-1;float cost=1e30f;for(unsigned j=0;j<activeLanes;++j)if(grid[layers-1][j].cost<cost){cost=grid[layers-1][j].cost;selected=int(j);}
 if(selected<0)return false;out.points.resize(layers);
 for(int i=int(layers)-1;i>=0;--i){const auto& node=grid[i][selected];out.points[i]={{node.p.x,node.p.y,node.p.z},stations[i]};selected=node.parent;}
 return true;
}
// Validate the arc a forward-facing car will actually drive, not just the
// straight chord to its aim. This catches posts inside that turning circle.
struct YellowArcDiagnostic {unsigned reason=0;float distance=0,deviation=0;Vec3 position{};bool terrainDrop=false,terrainLanded=false;};
static float YellowArcTrafficCost(const float* position,const float* heading,Vec3 goal,float speed,float halfWidth,const YellowTrafficPoint* cars,unsigned count){
 if(!count)return 0;
 float hn=mwel_math::Hypot(heading[0],heading[2]);if(hn<.01f)return 1e9f;
 float hx=heading[0]/hn,hz=heading[2]/hn,dx=goal.x-position[0],dz=goal.z-position[2],square=dx*dx+dz*dz;
 float forward=dx*hx+dz*hz,side=-dx*hz+dz*hx;if(forward<2||square<16)return 1e9f;
 float curve=2*side/square,angle=2*std::atan2(side,forward),length=fabs(curve)>.00001f?angle/curve:std::sqrt(square);
 float horizon=std::min(length,std::clamp(std::abs(speed)*1.4f+12,18.f,100.f)),cost=0;
 unsigned steps=unsigned(std::ceil(horizon/4));Vec3 previous{position[0],position[1],position[2]};
 for(unsigned i=1;i<=steps;++i){float distance=horizon*i/steps,priorDistance=horizon*(i-1)/steps;
  float along=fabs(curve)>.00001f?std::sin(curve*distance)/curve:distance,across=fabs(curve)>.00001f?(1-std::cos(curve*distance))/curve:0;
  Vec3 next{position[0]+hx*along-hz*across,position[1]+(goal.y-position[1])*distance/length,position[2]+hz*along+hx*across};
  float begin=YellowTrafficArrival(priorDistance,speed),end=YellowTrafficArrival(distance,speed);
  for(unsigned j=0;j<count;++j)if(!YellowPredictedTrafficClear(previous,next,cars[j],halfWidth+.5f,begin,end))cost+=YellowTrafficPenalty(cars[j]);
  previous=next;
 }return cost;
}
// 1 heading, 2 aim behind/too close, 3 arc length, 4 origin floor,
// 5 arc floor, 6 committed-path deviation, 7 wall, 8 support, 9 traffic.
static bool YellowLineArc(const CollisionWorld& world,const YellowRacingLine& line,float station,const float* position,const float* heading,
 Vec3 goal,float halfWidth,const YellowTrafficPoint* cars,unsigned carCount,float trafficSpeed=0,float sweepLimit=0,YellowArcDiagnostic* diagnostic=nullptr,float routeTolerance=3.5f,float halfLength=0,float cornerPadding=.025f,bool allowTerrainDrop=false){
 YellowTerrainDropScope terrainPolicy(allowTerrainDrop&&yellowTraversableSteps&&std::abs(trafficSpeed)>15.f);
 if(diagnostic)*diagnostic={};
 auto fail=[&](unsigned reason,Vec3 at,float distance=0,float deviation=0){if(diagnostic)*diagnostic={reason,distance,deviation,at};return false;};
 Vec3 from{position[0],position[1],position[2]};float hn=mwel_math::Hypot(heading[0],heading[2]);if(hn<.01f)return fail(1,from);
 float hx=heading[0]/hn,hz=heading[2]/hn,dx=goal.x-from.x,dz=goal.z-from.z;
 float forward=dx*hx+dz*hz,side=-dx*hz+dz*hx,square=dx*dx+dz*dz;if(forward<2||square<16)return fail(2,goal);
 float curvature=2*side/square,angle=2*std::atan2(side,forward),length=fabs(curvature)>.00001f?angle/curvature:std::sqrt(square);
 if(length>160||length<2)return fail(3,goal);
 RayHit ground;if(!world.Ray({from.x,from.y+1,from.z},{from.x,from.y-3,from.z},ground,true))return fail(4,from);
 float clearance=std::clamp(from.y-ground.point.y,.15f,1.f),width=std::clamp(halfWidth,.8f,3.5f)+.35f;
 float checked=sweepLimit>0?std::min(length,sweepLimit):length;
 Vec3 prior=from;unsigned steps=unsigned(std::ceil(checked/3));
 // The station window is identical for every sample of this arc. Determine
 // its enclosing index range once. Keep the original filter inside the range
 // so even non-monotonic or duplicate station input retains its semantics.
 unsigned routeBegin=unsigned(line.points.size()),routeEnd=0;
 for(unsigned j=1;j<line.points.size();++j){const auto& a=line.points[j-1];const auto& b=line.points[j];
  if(b.station<station-8||a.station>station+checked*1.7f+12)continue;
  routeBegin=std::min(routeBegin,j);routeEnd=j+1;
 }
 bool airborne=false,hadDrop=false;float departureFloor=ground.point.y,takeoffDistance=0,takeoffHeight=from.y,takeoffSlope=0;
 auto landingAgrees=[&](Vec3 probe,const RayHit& landing){
  float best=1e30f;Vec3 reference{};
  for(unsigned j=1;j<line.points.size();++j){const auto& a=line.points[j-1];const auto& b=line.points[j];if(b.station<station-8||a.station>station+checked*1.7f+12)continue;
   float dx=b.p[0]-a.p[0],dz=b.p[2]-a.p[2],square=dx*dx+dz*dz;if(square<.001f)continue;
   float t=std::clamp(((probe.x-a.p[0])*dx+(probe.z-a.p[2])*dz)/square,0.f,1.f);Vec3 point{a.p[0]+dx*t,a.p[1]+(b.p[1]-a.p[1])*t,a.p[2]+dz*t};
   float distance=std::hypot(point.x-probe.x,point.z-probe.z);if(distance<best){best=distance;reference=point;}
  }
  RayHit declared;
  return best<1e30f&&(!world.Ray({reference.x,reference.y+1,reference.z},{reference.x,reference.y-3,reference.z},declared,true)||std::abs(declared.point.y-landing.point.y)<=4.f);
 };
 for(unsigned i=1;i<=steps;++i){float distance=checked*i/steps,t=distance/length;
  float along=fabs(curvature)>.00001f?std::sin(curvature*distance)/curvature:distance;
  float across=fabs(curvature)>.00001f?(1-std::cos(curvature*distance))/curvature:0;
  Vec3 p{from.x+hx*along-hz*across,from.y+(goal.y-from.y)*t,from.z+hz*along+hx*across},surface;
  bool supported=!airborne&&YellowAimGround(world,p,yellowTerrainDrops?prior.y:p.y,clearance,surface);
  if(supported&&!hadDrop)departureFloor=surface.y-clearance;
  if(!supported){
   RayHit landing;bool lower=false;
   if(!yellowTerrainDrops||!YellowDropSupport(world,p,-hz,hx,width,departureFloor,landing,lower)||(!airborne&&!lower)||!landingAgrees(p,landing))return fail(5,p,distance);
   if(!airborne){
    const float previousDistance=checked*(i-1)/steps;
    takeoffDistance=previousDistance;takeoffHeight=prior.y;
    takeoffSlope=previousDistance>.1f?std::clamp((prior.y-from.y)/previousDistance,-.8f,.8f):std::clamp(-(ground.normal.x*hx+ground.normal.z*hz)/std::max(.4f,std::abs(ground.normal.y)),-.8f,.8f);
    airborne=hadDrop=true;
   }
   float travelled=distance-takeoffDistance,time=travelled/std::abs(trafficSpeed);
   if(time>3.f)return fail(5,p,distance);
   surface={p.x,takeoffHeight+takeoffSlope*travelled-4.905f*time*time,p.z};
   if(surface.y<=landing.point.y+clearance){surface.y=landing.point.y+clearance;airborne=false;}
  }
  if(!YellowGateEdgeClear(line.passage,prior,surface,station+distance,station+checked*(i-1)/steps))return fail(10,surface,distance);
  // Stay near the committed optimized path, including around intersections.
  float nearest=1e30f;
  for(unsigned j=routeBegin;j<routeEnd;++j){const auto& a=line.points[j-1];const auto& b=line.points[j];if(b.station<station-8||a.station>station+checked*1.7f+12)continue;
   float ex=b.p[0]-a.p[0],ez=b.p[2]-a.p[2],den=ex*ex+ez*ez;if(den<.01f)continue;
   float u=std::clamp(((surface.x-a.p[0])*ex+(surface.z-a.p[2])*ez)/den,0.f,1.f);
   if(!hadDrop&&fabs(surface.y-a.p[1]-u*(b.p[1]-a.p[1]))>3)continue;
   nearest=std::min(nearest,mwel_math::Hypot(surface.x-a.p[0]-u*ex,surface.z-a.p[2]-u*ez));
  }
  if(nearest>routeTolerance)return fail(6,surface,distance,nearest);
  unsigned supportFailure=0;bool support=airborne?YellowWallCorridor(world,prior,surface,width,true):YellowLineSupported(world,prior,surface,width,clearance,true,&supportFailure);
  if(!support){
   if(airborne)supportFailure=1;
   RayHit landing;bool lower=false;
   const bool dropSupport=yellowTerrainDrops&&supportFailure==2&&YellowDropSupport(world,surface,-hz,hx,width,departureFloor,landing,lower)&&lower&&landingAgrees(surface,landing);
   // A parallel wall brushing the outside of the swept body is steering
   // feedback, not a race-speed stop.  Keep the arc when a narrow centre
   // corridor and its ground support remain open; a pillar or frontal wall
   // still blocks that centre corridor and is rejected normally.
   if(!dropSupport&&(supportFailure!=1||!(airborne?YellowWallCorridor(world,prior,surface,.2f,true,.025f):YellowLineSupported(world,prior,surface,.2f,clearance,true,nullptr,.025f))))
    return fail(supportFailure==1?7:8,surface,distance);
  }
  if(halfLength>0){
   float previousDistance=checked*(i-1)/steps,step=distance-previousDistance;
   float beforeYaw=curvature*previousDistance,afterYaw=curvature*distance;
   float beforeX=hx*std::cos(beforeYaw)-hz*std::sin(beforeYaw),beforeZ=hz*std::cos(beforeYaw)+hx*std::sin(beforeYaw);
   float afterX=hx*std::cos(afterYaw)-hz*std::sin(afterYaw),afterZ=hz*std::cos(afterYaw)+hx*std::sin(afterYaw);
   float grade=hadDrop?heading[1]/hn:(step>.01f?(surface.y-prior.y)/step:0);
   // Sweep oriented body corners. Applying the entire car width normal to
   // each end's motion inflates a rotating tail along the car's length.
   // The centre corridor above checks the interior; these point tracks add
   // the nose/tail beyond it without counting body width twice.
   for(float part:{-halfLength,halfLength})for(float side:{-halfWidth,0.f,halfWidth}){
    Vec3 a{prior.x+beforeX*part-beforeZ*side,prior.y+grade*part,prior.z+beforeZ*part+beforeX*side};
    Vec3 b{surface.x+afterX*part-afterZ*side,surface.y+grade*part,surface.z+afterZ*part+afterX*side};
    // Body overhang is not a wheel contact point; road support is checked by
    // the centre corridor. Permit only an already penetrating corner's exit.
    // A clear centre track cannot excuse a blocked nose or tail: it would
    // accept a frontal post just beyond the centre's execution horizon.
    // Contact-aware corner checks already permit parallel scrapes/exits.
    if(!YellowWallCorridor(world,a,b,.05f,true,cornerPadding,&prior))return fail(7,b,distance);
   }
  }
  float a[]={prior.x,prior.y,prior.z},b[]={surface.x,surface.y,surface.z};
  float arrival=trafficSpeed>0?std::min(2.5f,(distance-checked/steps*.5f)/std::max(4.f,trafficSpeed)):0;
  if(!YellowTrafficCorridor(a,b,cars,carCount,width,arrival))return fail(9,surface,distance);prior=surface;
 }if(diagnostic){diagnostic->terrainDrop=hadDrop;diagnostic->terrainLanded=hadDrop&&!airborne;}return true;
}
static bool YellowRacingLineAim(const CollisionWorld& world,const YellowRacingLine& line,float station,const float* position,const float* heading,float speed,
 float halfWidth,const YellowTrafficPoint* cars,unsigned carCount,float* target,float& horizon){
 if(line.points.size()<3||station<line.points.front().station||station>=line.points.back().station-8)return false;
 float wanted=std::min(std::clamp(fabs(speed)*1.2f+20,40.f,100.f),line.points.back().station-station);
 // Fixed metre decrements replace multiplicative horizon collapses at seams.
 for(float look=wanted;look>=12;look-=4){Vec3 goal;if(!YellowLineSample(line.points,station+look,goal))continue;
  if(!YellowLineArc(world,line,station,position,heading,goal,halfWidth,cars,carCount))continue;
  target[0]=goal.x;target[1]=goal.y;target[2]=goal.z;horizon=look;return true;
 }return false;
}
