import {controls, cubic, roadPosition, distance, mix, split, profiles, node, road as addRoad, roadHeading, roadPitch, roadSection, backwardLanes} from './model.js';

export const modes = [
 ['straight','直線','slash'], ['curve','曲線','spline'], ['cubic','複合曲線','git-fork'],
 ['continuous','連続曲線','route'], ['grid','グリッド','grid-2x2'], ['replace','置換','undo-2']
];

export const finishes = [
 ['normal','標準'], ['grassed','緑地帯'], ['trees','並木'], ['wideWalk','幅広歩道'],
 ['barrier','防音壁'], ['parking','路上駐車'], ['bus','バスレーン'], ['tram','路面電車軌道'], ['bike','自転車レーン']
];
const radii={roundaboutSmall:9,roundabout:15,roundaboutLarge:24,roundaboutXL:34,culdesac:8};

export function requiredPoints(mode) {
 return ({curve:3,cubic:4,grid:3})[mode] ?? 2;
}

export function roadEndTangent(world,road,end){
 const c=controls(world,road),a=c[end==='a'?0:3],handle=c[end==='a'?1:2];
 return a.map((value,i)=>value-handle[i]);
}

function swapSides(road){
 [road.walkLeft,road.walkRight]=[road.walkRight,road.walkLeft];
 [road.wallLeft,road.wallRight]=[road.wallRight,road.wallLeft];
 for(const key of ['walk','side','wall']){
  const left=key+'L',right=key+'R';
  if(road.materials)[road.materials[left],road.materials[right]]=[road.materials[right],road.materials[left]];
  if(road.mirrors?.[key])road.mirrors[key]=road.mirrors[key]==='L'?'R':'L';
 }
 if(road.plants?.sides==='left'||road.plants?.sides==='right')
  road.plants.sides=road.plants.sides==='left'?'right':'left';
 if(road.bankAngle!=null||road.bankMode==='fixed')road.bankAngle=-(road.bankAngle??6);
}

export function reverseRoad(road){
 [road.a,road.b]=[road.b,road.a];[road.c1,road.c2]=[road.c2,road.c1];
 if(road.groundProfile)road.groundProfile=[...road.groundProfile].reverse();
 if(road.sections)road.sections=road.sections.map(s=>({...s,at:1-s.at,shift:s.shift==null?undefined:-s.shift,
  walkLeft:s.walkRight,walkRight:s.walkLeft,wallHeightL:s.wallHeightR,wallHeightR:s.wallHeightL})).reverse();
 const ends=[road.nodeSectionB,road.nodeSectionA];
 for(const [i,key] of ['nodeSectionA','nodeSectionB'].entries()){
  if(ends[i])road[key]=ends[i];
  else delete road[key];
 }
 const {bankStart,bankEnd}=road;
 road.bankStart=bankEnd==null?undefined:-bankEnd;road.bankEnd=bankStart==null?undefined:-bankStart;
 swapSides(road);
}

export function extendRoad(world,source,end,groundAt=()=>null){
 const start=world.nodes[source[end]],heading=roadHeading(world,source,end)+(end==='a'?Math.PI:0);
 const distance=30,dx=Math.cos(heading)*distance,dz=-Math.sin(heading)*distance;
 const grade=Math.tan(roadPitch(world,source,end))*(end==='a'?-1:1);
 const p=[start[0]+dx,start[1]+Math.max(-.5,Math.min(.5,grade))*distance,start[2]+dz];
 const ground=!profiles[source.type][3]&&!source.manualGrade?groundAt(...p):null;
 if(ground!==null&&Math.abs(ground-p[1])<25)p[1]=ground;
 const r=structuredClone(source),section=roadSection(source,end==='a'?0:1);
 const override=end==='a'?source.nodeSectionA:source.nodeSectionB;
 r.lanes=override?source.lanes:Math.max(1,Math.round(section.lanes));
 const width=section.width/r.lanes;
 r.laneWidth=!override&&width<50?width:source.laneWidth;
 const back=override?backwardLanes(source):section.backward;
 r.backward=Math.round(end==='a'?r.lanes-back:back);r.forward=r.lanes-r.backward;
 if(end==='a')swapSides(r);
 const bank=end==='a'?source.bankStart:source.bankEnd;
 r.bankStart=bank==null?undefined:bank*(end==='a'?-1:1);delete r.bankEnd;
 delete r.sections;
 delete r.nodeSectionA;delete r.nodeSectionB;
 if(override){
  r.nodeSectionA={...override};
  if(end==='a'){
   delete r.nodeSectionA.forward;delete r.nodeSectionA.backward;
   if(Object.hasOwn(override,'forward'))r.nodeSectionA.backward=override.forward;
   if(Object.hasOwn(override,'backward'))r.nodeSectionA.forward=override.backward;
  }
 }else if(width>=50||source.sections?.length){
  const crossSection=end==='a'?{...section,shift:-section.shift,walkLeft:section.walkRight,walkRight:section.walkLeft,
   wallHeightL:section.wallHeightR,wallHeightR:section.wallHeightL}:section;
  r.sections=[0,1].map(at=>({...crossSection,at,lanes:r.lanes,backward:r.backward}));
 }
 delete r.groundProfile;
 r.manualGrade=ground===null;
 if(r.manualGrade)r.drape=false;
 const c1=mix(start,p,1/3);c1[1]=start[1]+Math.max(-2,Math.min(2,grade))*distance/3;
 const next=addRoad(world,source[end],node(world,p),r.type,c1,mix(start,p,2/3));
 Object.assign(next,r,{id:next.id,a:next.a,b:next.b,c1:next.c1,c2:next.c2,smoothJoin:true});
 return next;
}

export function linePlacements(points,spacing){
 if(points.length<2)return [];
 const first=points[0],last=points.at(-1);
 const ctrl=points.length===3?
  [first,mix(first,points[1],2/3),mix(last,points[1],2/3),last]:
  [first,mix(first,last,1/3),mix(first,last,2/3),last];
 const output=[first];
 let walked=0,next=spacing,previous=first;
 for(let i=1;i<=160;i++){
  const current=cubic(ctrl,i/160),length=distance(previous,current);
  while(length>0&&walked+length>=next&&output.length<500){
   output.push(mix(previous,current,(next-walked)/length));
   next+=spacing;
  }
  walked+=length;previous=current;
 }
 return output;
}

export function laidSegments(points, mode, spacing, parallelOffset=0) {
 const first=points[0], last=points.at(-1);
 if(!first || !last || distance(first.p,last.p)<.8) return [];
 let segments;
 if(mode==='grid' && points.length===3){
  const origin=first.p, direction=points[1].p;
  const width=distance(origin,direction);
  if(width<2)return [];
  const dx=(direction[0]-origin[0])/width, dz=(direction[2]-origin[2])/width;
  const depth=(last.p[0]-origin[0])*-dz+(last.p[2]-origin[2])*dx;
  if(Math.abs(depth)<2)return [];
  const nx=Math.min(48,Math.max(1,Math.round(width/spacing)));
  const nz=Math.min(48,Math.max(1,Math.round(Math.abs(depth)/spacing)));
  const point=(i,j)=>[
   origin[0]+dx*width*i/nx-dz*depth*j/nz,
   mix(origin,last.p,j/nz)[1]+(direction[1]-origin[1])*i/nx,
   origin[2]+dz*width*i/nx+dx*depth*j/nz
  ];
  const lattice=Array.from({length:nz+1},(_,j)=>Array.from({length:nx+1},(_,i)=>
   i===0&&j===0?first:i===nx&&j===0?points[1]:{p:point(i,j), connect: true}));
  segments=lattice.flatMap((row,j)=>row.flatMap((a,i)=>[
   ...(i<nx?[{a,b:row[i+1]}]:[]), ...(j<nz?[{a,b:lattice[j+1][i]}]:[])
  ]));
 }else{
  const a=first.p,b=last.p;
  let c1=null,c2=null;
  if(mode==='cubic'&&points.length>=4){c1=points[1].p;c2=points[2].p;}
  else if(mode==='continuous'){
   const span=distance(a,b),incoming=first.tangent,approach=incoming&&Math.hypot(...incoming);
   c1=approach>.001?a.map((v,i)=>v+incoming[i]*span/(3*approach)):mix(a,b,1/3);
   c2=mix(a,b,2/3);
  }else if(['curve','cubic'].includes(mode)&&points.length>=3){
   const control=points[1].p;
   c1=mix(a,control,2/3);c2=mix(b,control,2/3);
  }
  segments=[{a:first,b:last,c1,c2,smoothJoin:mode==='continuous'}];
 }
 if(parallelOffset&&mode!=='grid'){
  const {a,b,c1,c2}=segments[0], c=[a.p,c1??mix(a.p,b.p,1/3),c2??mix(a.p,b.p,2/3),b.p];
  const offsetPoint=(point,t)=>{
   const before=t===0?c[0]:t===1?c[2]:cubic(c,t-.01);
   const after=t===0?c[1]:t===1?c[3]:cubic(c,t+.01);
   const dx=after[0]-before[0],dz=after[2]-before[2],len=Math.hypot(dx,dz)||1;
   return [point[0]-dz/len*parallelOffset,point[1],point[2]+dx/len*parallelOffset];
  };
  const from=offsetPoint(a.p,0),to=offsetPoint(b.p,1);
  segments.push({a:{p:from,connect:true},b:{p:to,connect:true},smoothJoin:mode==='continuous',
   c1:c1&&(mode==='continuous'?c1.map((v,i)=>v+from[i]-a.p[i]):offsetPoint(c1,1/3)),
   c2:c2&&(mode==='continuous'?c2.map((v,i)=>v+to[i]-b.p[i]):offsetPoint(c2,2/3))});
 }
 return segments;
}

export function junctionLayout(type,p){
 const spoke=(x,z)=>({p:[p[0]+x,p[1],p[2]+z],connect:true});
 const center={p,connect:true};
 if(type==='tee'||type==='cross'){
  const dirs=type==='tee'?[[16,0],[-16,0],[0,16]]:[[16,0],[-16,0],[0,16],[0,-16]];
  return dirs.map(([x,z])=>({a:center,b:spoke(x,z)}));
 }
 const radius=radii[type];
 if(radius){
  const circle=[[radius,0],[0,radius],[-radius,0],[0,-radius]].map(([x,z])=>spoke(x,z));
  const k=radius*.55228475;
  const curve=circle.map((a,i)=>{
   const b=circle[(i+1)%4],ax=(a.p[0]-p[0])/radius,az=(a.p[2]-p[2])/radius;
   const bx=(b.p[0]-p[0])/radius,bz=(b.p[2]-p[2])/radius;
   return {a,b,c1:[a.p[0]-az*k,p[1],a.p[2]+ax*k],c2:[b.p[0]+bz*k,p[1],b.p[2]-bx*k],type:'roundway'};
  });
  const arms=type==='culdesac'?[0]:[0,1,2,3];
  return [...curve,...arms.map(i=>({a:circle[i],
   b:spoke((circle[i].p[0]-p[0])*1.65,(circle[i].p[2]-p[2])*1.65)}))];
 }
 const left=spoke(-75,0),right=spoke(75,0), north=spoke(0,-55),south=spoke(0,55);
 const elevated=(point)=>({p:[point.p[0],point.p[1]+8,point.p[2]],connect:true,offset:8});
 return [
  {a:left,b:right,type:'highway'}, {a:elevated(north),b:elevated(south),type:'bridge'},
  {a:left,b:elevated(north),c1:spoke(-40,0).p,c2:elevated(spoke(-12,-35)).p,type:'ramp',manualGrade:true},
  {a:right,b:elevated(south),c1:spoke(40,0).p,c2:elevated(spoke(12,35)).p,type:'ramp',manualGrade:true},
  ...(type==='clover'?[
   {a:left,b:elevated(south),c1:spoke(-53,45).p,c2:elevated(spoke(-34,55)).p,type:'ramp',manualGrade:true},
   {a:right,b:elevated(north),c1:spoke(53,-45).p,c2:elevated(spoke(34,-55)).p,type:'ramp',manualGrade:true}
  ]:[])
 ];
}

export function convertJunction(world,centerId,type){
 if(!radii[type]||type==='culdesac'||!centerId)return false;
 const radius=radii[type],center=world.nodes[centerId];
 const arms=world.roads.filter(road=>road.a===centerId||road.b===centerId);
 if(arms.length<3||arms.some(road=>profiles[road.type][3]))return false;
 const cuts=arms.map(road=>{
  const forward=road.a===centerId,source=controls(world,road);
  const path=forward?source:[...source].reverse();
  let lo=0,hi=0;
  while(hi<1&&distance(cubic(path,hi),center)<radius){lo=hi;hi=Math.min(1,hi+.04);}
  if(hi>=.985)return null;
  for(let i=0;i<15;i++){
   const mid=(lo+hi)/2;
   if(distance(cubic(path,mid),center)<radius)lo=mid;else hi=mid;
  }
  return {road,forward,t:forward?hi:1-hi};
 });
 if(cuts.some(cut=>!cut))return false;
 const angles=cuts.map(({road,t})=>{
  const p=cubic(controls(world,road),t);return Math.atan2(p[2]-center[2],p[0]-center[0]);
 }).sort((a,b)=>a-b);
 if(angles.some((angle,i)=>(angles[(i+1)%angles.length]-angle+2*Math.PI)%(2*Math.PI)<.04))return false;
 const points=[];
 for(const {road,forward,t} of cuts){
  const id=split(world,road,t);
  const inner=forward?road:world.roads.at(-1);
  world.roads.splice(world.roads.indexOf(inner),1);
  const point=world.nodes[id];
  points.push({id,theta:Math.atan2(point[2]-center[2],point[0]-center[0])});
 }
 delete world.nodes[centerId];
 points.sort((a,b)=>a.theta-b.theta);
 for(let i=0;i<points.length;i++){
  const start=points[i],end=points[(i+1)%points.length];
  const width=(end.theta-start.theta+2*Math.PI)%(2*Math.PI);
  const n=Math.max(1,Math.ceil(width/(Math.PI/2))),offset=radius*4/3*Math.tan(width/n/4);
  let a=start.id;
  for(let j=1;j<=n;j++){
   const p=start.theta+width*(j-1)/n,q=start.theta+width*j/n;
   const b=j===n?end.id:node(world,[center[0]+radius*Math.cos(q),center[1],center[2]+radius*Math.sin(q)]);
   const u=world.nodes[a],v=world.nodes[b];
   addRoad(world,a,b,'roundway',[u[0]-offset*Math.sin(p),u[1],u[2]+offset*Math.cos(p)],
    [v[0]+offset*Math.sin(q),v[1],v[2]-offset*Math.cos(q)]);
   a=b;
  }
 }
 return true;
}

function flatPieces(world,road){
 const ctrl=controls(world,road),length=distance(ctrl[0],ctrl[1])+distance(ctrl[1],ctrl[2])+distance(ctrl[2],ctrl[3]);
 const steps=road.c1||road.c2||road.groundProfile?Math.min(256,Math.max(12,Math.ceil(length/2.4))):1;
 const points=Array.from({length:steps+1},(_,i)=>roadPosition(world,road,i/steps,ctrl));
 const [x0,z0]=[Math.min(...points.map(q=>q[0])),Math.min(...points.map(q=>q[2]))];
 const [x1,z1]=[Math.max(...points.map(q=>q[0])),Math.max(...points.map(q=>q[2]))];
 return {points,steps,x0,x1,z0,z1};
}

function lineCross(a,b,c,d){
 const ux=b[0]-a[0],uz=b[2]-a[2],vx=d[0]-c[0],vz=d[2]-c[2];
 const cross=ux*vz-uz*vx;
 if(Math.abs(cross)<.001)return null;
 const dx=c[0]-a[0],dz=c[2]-a[2],i=(dx*vz-dz*vx)/cross,j=(dx*uz-dz*ux)/cross;
 if(i< -1e-6||i>1+1e-6||j< -1e-6||j>1+1e-6||Math.abs(mix(a,b,i)[1]-mix(c,d,j)[1])>.95)return null;
 return [i,j];
}

function refineCrossing(w,a,b,f,g){
 const ca=controls(w,a),cb=controls(w,b);
 for(let i=0;i<7;i++){
  const p=roadPosition(w,a,f,ca),q=roadPosition(w,b,g,cb);
  if(distance(p,q)<.003)break;
  const tangent=(c,t)=>{
   const min=Math.max(0,t-.0001),max=Math.min(1,t+.0001);
   const u=cubic(c,min),v=cubic(c,max);return [(v[0]-u[0])/(max-min),(v[2]-u[2])/(max-min)];
  };
  const [ax,az]=tangent(ca,f),[bx,bz]=tangent(cb,g),den=ax*bz-az*bx;
  if(Math.abs(den)<1e-6)break;
  const dx=q[0]-p[0],dz=q[2]-p[2];
  f=Math.max(0,Math.min(1,f+(dx*bz-dz*bx)/den));
  g=Math.max(0,Math.min(1,g+(dx*az-dz*ax)/den));
 }
 const aPoint=roadPosition(w,a,f,ca),bPoint=roadPosition(w,b,g,cb);
 return distance(aPoint,bPoint)<.055&&Math.abs(aPoint[1]-bPoint[1])<=.75?{f,g,posA:aPoint,posB:bPoint}:null;
}

export function connectCrossings(world,added){
 const queue=[...added],limit=added.length+192;
 for(let pass=0;queue.length&&pass<limit;pass++){
  const first=queue.shift();
  if(profiles[first.type][3])continue;
  const a=flatPieces(world,first);
  let intersection=null;
  for(const second of world.roads){
   if(first===second||profiles[second.type][3])continue;
   const b=flatPieces(world,second);
   if(a.x1<b.x0||b.x1<a.x0||a.z1<b.z0||b.z1<a.z0)continue;
   for(let i=0;i<a.steps&&!intersection;i++)for(let j=0;j<b.steps&&!intersection;j++){
    const local=lineCross(a.points[i],a.points[i+1],b.points[j],b.points[j+1]);
    if(!local)continue;
    const found=refineCrossing(world,first,second,(i+local[0])/a.steps,(j+local[1])/b.steps);
    if(!found)continue;
    const {f,g,posA,posB}=found;
    const endA=[first.a,first.b].find(id=>distance(world.nodes[id],posA)<.13);
    const endB=[second.a,second.b].find(id=>distance(world.nodes[id],posB)<.13);
    if(endA&&endB){
     if(endA!==endB&&distance(world.nodes[endA],world.nodes[endB])<.06&&Math.abs(world.nodes[endA][1]-world.nodes[endB][1])<.15){
      for(const r of world.roads)for(const key of ['a','b'])if(r[key]===endB)r[key]=endA;
      delete world.nodes[endB];
     }
     continue;
    }
    intersection={second,f,g,endA,endB};
   }
   if(intersection)break;
  }
  if(!intersection)continue;
  const {second,f,g,endA,endB}=intersection;
  const shared=endA??endB??node(world,roadPosition(world,first,f));
  if(!endB)split(world,second,g,shared);
  if(!endA){
   split(world,first,f,shared);
   queue.push(first,world.roads.at(-1));
  }else queue.push(first);
 }
}
