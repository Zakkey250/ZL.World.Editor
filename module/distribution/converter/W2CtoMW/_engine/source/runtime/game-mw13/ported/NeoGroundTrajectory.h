#pragma once
static std::vector<YellowRecoveryPoint> NeoGroundTrajectory(const CollisionWorld& world,const std::vector<YellowRecoveryPoint>& road,float station,const float* position,float speed,float back=16.f,bool followSurface=false){
 Vec3 base{};RayHit ground;
 if(road.size()<2||!YellowLineSample(road,station,base)||!world.Ray({position[0],position[1]+1,position[2]},{position[0],position[1]-3,position[2]},ground,true))return road;
 // Replay of the second W2C canyon: a lagging cursor sampled a point 18 m
 // behind the supported body. Carrying that point's height bias down the
 // changing slope put the next floor ray below the real asphalt. Anchor the
 // local surface walk at the bounded X/Z projection instead. This proposes
 // no race progress; the caller still verifies support/deck and its cursor.
 if(followSurface&&mwel_math::Hypot(base.x-position[0],base.z-position[2])>12.f){
  float local=station;Vec3 nearest{};
  if(NeoProjectRoad(road,{position[0],position[1],position[2]},station,local,40.f,std::numeric_limits<float>::max(),90.f)&&
     YellowLineSample(road,local,nearest)&&mwel_math::Hypot(nearest.x-position[0],nearest.z-position[2])<=12.f){station=local;base=nearest;}
 }
 float bias=position[1]-base.y,clearance=std::clamp(position[1]-ground.point.y,.15f,1.f);
 // Event-owned curves may interpolate above a descending road. Follow the
 // measured floor in short steps instead of carrying one stale height bias
 // down the entire hill. Each step uses the previous triangle's local plane
 // and a narrow floor ray; it cannot search through an overpass to a new deck.
 if(followSurface){
  RayHit authoredSupport;const float deckLimit=std::min(4.f,1.f+.35f*mwel_math::Hypot(position[0]-base.x,position[2]-base.z));
  if(world.Ray({base.x,base.y+1,base.z},{base.x,base.y-3,base.z},authoredSupport,true)&&std::abs(authoredSupport.point.y-ground.point.y)>deckLimit)return road;
  auto follow=[&](Vec3 point,const RayHit& previous,RayHit& next){
   const auto n=previous.normal;if(!std::isfinite(n.y)||std::abs(n.y)<.4f)return false;
   float expected=previous.point.y-(n.x*(point.x-previous.point.x)+n.z*(point.z-previous.point.z))/n.y;
   if(!std::isfinite(expected)||!world.Ray({point.x,expected+1.f,point.z},{point.x,expected-1.f,point.z},next,true))return false;
   return std::abs(next.point.y-expected)<=.9f;
  };
  RayHit anchor;
  if(mwel_math::Hypot(base.x-position[0],base.z-position[2])<=12.f&&follow(base,ground,anchor)){
   const float start=std::max(road.front().station,station-std::clamp(back,16.f,220.f)),end=std::min(road.back().station,station+mwneo::SpeedHorizon(speed)+24);
   std::vector<YellowRecoveryPoint> before,after;
   YellowRecoveryPoint center{{base.x,anchor.point.y+clearance,base.z},station};
   auto walk=[&](float finish,float direction,std::vector<YellowRecoveryPoint>& output){
    RayHit previous=anchor;float cursor=station;
    while(direction*(finish-cursor)>.001f){
     float step=std::min(4.f,std::abs(finish-cursor)),nextStation=cursor;Vec3 q{};RayHit hit;bool supported=false;
     // Refine only a slope break; the floor window stays narrow instead of
     // jumping vertically to a nearby bridge or ceiling.
     for(unsigned attempt=0;attempt<3;++attempt){nextStation=cursor+direction*step;
      if(YellowLineSample(road,nextStation,q)&&follow(q,previous,hit)){supported=true;break;}step*=.5f;}
     if(!supported)break;
     output.push_back({{q.x,hit.point.y+clearance,q.z},nextStation});previous=hit;cursor=nextStation;
    }
   };
   walk(start,-1,before);walk(end,1,after);
   std::reverse(before.begin(),before.end());
   const float first=before.empty()?station:before.front().station,last=after.empty()?station:after.back().station;
   std::vector<YellowRecoveryPoint> result;result.reserve(road.size()+before.size()+after.size()+1);
   for(const auto& q:road)if(q.station<first)result.push_back(q);
   result.insert(result.end(),before.begin(),before.end());result.push_back(center);result.insert(result.end(),after.begin(),after.end());
   for(const auto& q:road)if(q.station>last)result.push_back(q);
   return result;
  }
 }

 // Long green curves can differ from the measured hill by more than 8 m.
 // The correction is measured from the car's supported floor; limiting the
 // authored-to-body offset freezes otherwise valid guidance at that boundary.
 // Each floor ray remains narrow, and projection verifies the actual deck.
 if(!std::isfinite(bias))return road;
 RayHit authoredFloor;
 float deckTolerance=std::min(4.f,1.f+.35f*mwel_math::Hypot(position[0]-base.x,position[2]-base.z));
 bool supportedReference=world.Ray({base.x,base.y+1,base.z},{base.x,base.y-3,base.z},authoredFloor,true);
 if(supportedReference&&
    fabs(authoredFloor.point.y-ground.point.y)>deckTolerance)return road;
 // Recovery checks poses much farther behind than ordinary guidance. Ground
 // the requested search window too; otherwise those poses keep interpolated
 // authored heights and every valid hill-road placement can be rejected.
 const float start=std::max(road.front().station,station-std::clamp(back,16.f,220.f)),end=std::min(road.back().station,station+mwneo::SpeedHorizon(speed)+24);
 std::vector<YellowRecoveryPoint> result;result.reserve(road.size()+unsigned((end-start)/4)+2);
 for(const auto& q:road)if(q.station<start)result.push_back(q);
 for(float s=start;;s=std::min(s+4,end)){
  Vec3 q{},surface{};if(!YellowLineSample(road,s,q))return road;
  // Even where the authored X/Z is inside a wall, carry the measured height
  // offset so adjacent lane candidates can find the same actual road deck.
  // A supported reference on a hill can be below the displaced car. Use its
  // actual road deck before applying the car-to-reference height difference.
  // Unsupported spline heights still use the measured correction; the
  // different-deck guard above remains intact.
  if(supportedReference&&YellowAimGround(world,q,q.y,clearance,surface))q=surface;
  else{q.y+=bias;if(YellowAimGround(world,q,q.y,clearance,surface))q=surface;}
  result.push_back({{q.x,q.y,q.z},s});if(s>=end)break;
 }
 for(const auto& q:road)if(q.station>end)result.push_back(q);
 return result;
}
