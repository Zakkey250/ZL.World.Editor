import {controls,cubic,roadPosition,roadSectionStops,distance,terrainAt,profiles,roadFinish,roadWalls,roadMedianType,roadTexturePeriod,phasedRoadSurfaces} from './model.js';
export {roadFinish};

export function tunnelSection(type){
 if(type.startsWith('shieldTunnel'))return Array.from({length:17},(_,i)=>{
  const angle=Math.PI*1.14-i*Math.PI*1.28/16;return [Math.cos(angle)/Math.cos(.14*Math.PI),1.54+3.62*Math.sin(angle)];
 });
 if(type==='archedTunnel'||type==='horseshoeTunnel'){
  const shoulder=type==='horseshoeTunnel'?2.1:3.05;
  return [[-1,0],...Array.from({length:13},(_,i)=>[-Math.cos(i*Math.PI/12),shoulder+(5.3-shoulder)*Math.sin(i*Math.PI/12)]),[1,0]];
 }
 const crown=type==='boxTunnel'?6.25:5.2;
 return [[-1,0],[-1,crown],[1,crown],[1,0]];
}

const dimensions=['median','medianHeight','walkLeft','walkRight','walkHeight','side','wallHeightL','wallHeightR','shift','clearance'];
const blend=(a,b,t)=>a+(b-a)*t;
const sum=widths=>widths.reduce((total,width)=>total+width,0);
const blendSlots=(a,b,t)=>Array.from({length:Math.max(a.length,b.length)},(_,i)=>blend(a[i]??0,b[i]??0,t));
const slotWeights=count=>Array.from({length:Math.ceil(count)},(_,i)=>Math.min(1,count-i));
const slotMin=(a,b)=>a.slice(0,b.length).map((width,i)=>Math.min(width,b[i]));
export const laneSlots=(row,side)=>side<0?row.backSlots:row.forwardSlots;
export function laneBoundary(row,side,index){
 return row.medianLeft+(side>0?row.median:0)+side*sum(laneSlots(row,side).slice(0,index));
}
function measure(row){
 const backWidth=sum(row.backSlots),forwardWidth=sum(row.forwardSlots);
 row.half=(backWidth+forwardWidth+row.median)/2;
 row.medianLeft=-row.half+backWidth;
 row.walk=Math.max(row.walkLeft,row.walkRight);
 row.extent=row.half+row.walk+row.side;
 return row;
}
export function rowDimensions(road,t){
 const [a,b,tween]=roadSectionStops(road,t);
 const lanes=blend(a.lanes,b.lanes,tween),lane=blend(a.width,b.width,tween)/lanes;
 const back=blend(a.backward,b.backward,tween);
 const backSlots=blendSlots(slotWeights(a.backward),slotWeights(b.backward),tween).map(width=>width*lane);
 const forwardSlots=blendSlots(slotWeights(a.lanes-a.backward),slotWeights(b.lanes-b.backward),tween).map(width=>width*lane);
 const row={lanes,back,lane,backSlots,forwardSlots};
 for(const key of dimensions)row[key]=blend(a[key],b[key],tween);
 if(!row.walkLeft&&!row.walkRight)row.walkHeight=0;
 if(!row.median)row.medianHeight=0;
 return measure(row);
}
export const walkWidthAt=(row,side)=>side<0?row.walkLeft:row.walkRight;
export const roadExtentAt=(row,side)=>row.half+walkWidthAt(row,side)+row.side;
const radians=Math.PI/180;
const smoothstep=x=>{const t=Math.min(1,Math.max(0,x));return t*t*(3-2*t);};
export function roadEdge(world,road,row,n,height=0){
 const offset=n<0?Math.max(n,-row.leftLimit):Math.min(n,row.rightLimit);
 const bank=row.bank??0,horizontal=offset*Math.cos(bank);
 const x=row.p[0]+row.nx*(horizontal+(row.shift??0)),z=row.p[2]+row.nz*(horizontal+(row.shift??0));
 const drape=road.drape&&world.landscape;
 const tilted=road.bankMode&&road.bankMode!=='off'||road.bankStart!=null||road.bankEnd!=null||bank!==0;
 const y=drape&&!row.fixedSeam?Math.max(row.p[1],terrainAt(world,tilted?row.p[0]:x,tilted?row.p[2]:z)):row.p[1];
 return [x,y+.17+(row.bankLift??0)+height+offset*Math.sin(bank),z];
}
function curveFrame(c,t){
 const [a,b,d,e]=c, v=1-t;
 const derivative=i=>3*(v*v*(b[i]-a[i])+2*v*t*(d[i]-b[i])+t*t*(e[i]-d[i]));
 const second=i=>6*(v*(d[i]-2*b[i]+a[i])+t*(e[i]-2*d[i]+b[i]));
 let x=derivative(0),z=derivative(2);
 const magnitude=Math.hypot(x,z),curvature=magnitude>1e-6?(x*second(2)-z*second(0))/magnitude**3:0;
 if(magnitude<=1e-6){x=e[0]-a[0];z=e[2]-a[2];}
 const n=Math.hypot(x,z)||1,limit=Math.max(.04,.88/Math.abs(curvature));
 return {nx:-z/n,nz:x/n,curvature,leftLimit:curvature<0?limit:Infinity,rightLimit:curvature>0?limit:Infinity};
}
function roadRow(w,r,c,t,d){
 return {t,p:roadPosition(w,r,t,c),d,...rowDimensions(r,t),...curveFrame(c,t)};
}
function sampleRoad(w,r){
 const c=controls(w,r),estimate=distance(c[0],c[1])+distance(c[1],c[2])+distance(c[2],c[3]);
 const n=Math.min(512,Math.max(16,Math.ceil(estimate/1.3)));
 const parameters=[...new Set([...Array.from({length:n+1},(_,i)=>i/n),...(r.sections??[]).map(s=>s.at)])].sort((a,b)=>a-b);
 const rows=[];
 for(const t of parameters){
  const row=roadRow(w,r,c,t,0),prev=rows.at(-1);
  row.d=prev?prev.d+distance(row.p,prev.p):0;rows.push(row);
 }
 const length=rows.at(-1).d;
 return {road:r,c,rows,length,start:0,end:length};
}
function rawBank(run,row){
 const r=run.road;
 if(r.bankMode==='fixed')return (r.bankAngle??6)*radians;
 if(r.bankMode!=='auto')return 0;
 const limit=(r.bankMax??10)*radians,speed=(r.designSpeed??120)/3.6;
 const interval=6/Math.max(1,run.length);
 const values=[-2,-1,0,1,2].map(i=>{
  const curvature=curveFrame(run.c,Math.min(1,Math.max(0,row.t+i*interval))).curvature;
  return Math.max(-limit,Math.min(limit,Math.atan(-speed*speed*curvature/9.81)));
 });
 return values.reduce((a,b)=>a+b,0)/values.length;
}
function configureRow(world,run,row){
 const {road,start,end,length}=run,taper=Math.min(25,(end-start)*.35)||1;
 const before=Math.max(0,row.d-start),after=Math.max(0,end-row.d);
 row.textureDirection=run.textureDirection??1;
 row.textureD=(run.textureOrigin??0)+row.textureDirection*row.d;
 if(run.textureCycles)row.textureCycles=Object.fromEntries(phasedRoadSurfaces.map(slot=>
  [slot,run.textureCycles[slot]+row.textureDirection*row.d/roadTexturePeriod(road,slot)]));
 const seam=row.t===0?run.startSeam:row.t===1?run.endSeam:null;
 if(seam){const {profile,original,...frame}=seam;Object.assign(row,frame,{fixedSeam:true});}
 const spanLimit=run.startSeam&&run.endSeam?.5:.9;
 const taperLength=Math.min(road.taperLength??60,(end-start)*spanLimit)||1;
 for(const [join,d] of [[run.startSeam,before],[run.endSeam,after]]){
  if(!join||d>=taperLength)continue;
  const {profile:target,original}=join,f=1-smoothstep(d/taperLength);
  for(const key of dimensions){
   const adjusted=row[key]+(target[key]-original[key])*f;
   row[key]=key==='shift'?adjusted:Math.max(0,adjusted);
  }
  for(const key of ['backSlots','forwardSlots']){
   row[key]=Array.from({length:Math.max(row[key].length,target[key].length,original[key].length)},(_,i)=>
    Math.max(0,(row[key][i]??0)+((target[key][i]??0)-(original[key][i]??0))*f));
  }
  measure(row);
 }
 const into=smoothstep(before/taper),out=smoothstep(after/taper);
 const startBank=run.startBank??(road.bankStart??0)*radians,endBank=run.endBank??(road.bankEnd??0)*radians;
 row.bank=startBank*(1-into)+endBank*(1-out)+rawBank(run,row)*Math.max(0,into+out-1);
 if(road.bankStart!=null||road.bankEnd!=null){
  // FRS NodeBanks uses distance over the full segment, including trimmed junction mouths.
  const f=smoothstep(row.d/length),base=rawBank(run,row);
  const adjustmentA=road.bankStart==null?0:startBank-rawBank(run,run.rows[0]);
  const adjustmentB=road.bankEnd==null?0:endBank-rawBank(run,run.rows.at(-1));
  row.bank=road.bankStart!=null&&road.bankEnd!=null?blend(startBank,endBank,f):
   Math.max(-Math.PI/4,Math.min(Math.PI/4,base+blend(adjustmentA,adjustmentB,f)));
 }
 const connected=t=>t===0?run.startWalls:t===1?run.endWalls:null;
 if(row.d===start||row.d===end){
  row.wallCaps=connected(row.t)?.caps??[true,true];
  row.tunnelContinues=connected(row.t)?.tunnel??false;
  row.bridgeContinues=connected(row.t)?.bridge??false;
 }
 if(row.bank&&['plain','coast'].includes(world.landscape)&&!['bridge','tunnel','cut'].includes(profiles[road.type][3])){
  const side=row.bank>0?-1:1,edge=roadEdge(world,road,row,side*roadExtentAt(row,side));
  const drop=Math.abs((edge[0]-row.p[0])*row.nx+(edge[2]-row.p[2])*row.nz)*Math.abs(Math.tan(row.bank));
  row.bankLift=Math.max(0,Math.min(drop,terrainAt(world,edge[0],edge[2])+.03-edge[1]));
 }
 const opening=Math.min(10,(end-start)*.25)||1;
 const openingScale=d=>smoothstep((d-opening*.3)/(opening*.7));
 row.medianScale=Math.min(start>0?openingScale(before):1,end<length?openingScale(after):1);
 row.medianCap=row.d===0&&!run.openStart||row.d===length&&!run.openEnd;
 return row;
}
function sharedProfile(p,q,sign,ar,br){
 const sameMedian=roadMedianType(ar)===roadMedianType(br);
 const compatibleWall=roadWalls(ar).style===roadWalls(br).style;
 const left=side=>side<0?'Left':'Right',wall=side=>side<0?'L':'R';
 const delta=p.half-q.half;
 const shift=delta>1e-5?q.shift*sign:delta< -1e-5?p.shift:(p.shift+q.shift*sign)/2;
 return {backSlots:slotMin(p.backSlots,laneSlots(q,-sign)),forwardSlots:slotMin(p.forwardSlots,laneSlots(q,sign)),
  median:sameMedian?Math.min(p.median,q.median):0,medianHeight:sameMedian?Math.min(p.medianHeight,q.medianHeight):0,
  walkLeft:Math.min(p.walkLeft,q['walk'+left(-sign)]),walkRight:Math.min(p.walkRight,q['walk'+left(sign)]),
  walkHeight:Math.min(p.walkHeight,q.walkHeight),side:Math.min(p.side,q.side),
  wallHeightL:compatibleWall?Math.min(p.wallHeightL,q['wallHeight'+wall(-sign)]):0,
  wallHeightR:compatibleWall?Math.min(p.wallHeightR,q['wallHeight'+wall(sign)]):0,
  shift,clearance:Math.min(p.clearance,q.clearance)};
}
function smoothJoin(arms,settings){
 if(arms.length!==2||settings)return false;
 const [a,b]=arms,ar=a.run.road,br=b.run.road;
 const structureA=profiles[ar.type][3],structureB=profiles[br.type][3];
 const structureTransition=structureA!==structureB&&[structureA,structureB].some(type=>type==='tunnel'||type==='bridge'||type==='cut');
 if(!structureTransition&&ar.lanes===br.lanes&&ar.laneWidth===br.laneWidth&&![ar,br].some(r=>{
  const walls=roadWalls(r);
  return r.smoothJoin||r.sections?.length||r.nodeSectionA||r.nodeSectionB||r.medianType&&r.medianType!=='none'||r.bankMode&&r.bankMode!=='off'||r.bankStart||r.bankEnd||walls.left||walls.right;
 }))return false;
 if(structureA!==structureB&&!structureTransition||roadFinish(ar)!==roadFinish(br)&&!structureTransition)return false;
 const sameDirection=a.end!==b.end,sign=sameDirection?1:-1,p=a.profile,q=b.profile;
 const alignment=(p.nx*q.nx+p.nz*q.nz)*sign,continuation=ar.smoothJoin||br.smoothJoin||structureTransition;
 if(alignment<(continuation?.975:.999))return false;
 const profile=sharedProfile(p,q,sign,ar,br);
 if(sum(profile.backSlots)+sum(profile.forwardSlots)<.05)return false;
 const aKey=a.end==='a'?'bankStart':'bankEnd',bKey=b.end==='a'?'bankStart':'bankEnd';
 const valueA=ar[aKey],valueB=br[bKey];
 const shared=valueA!=null&&valueB!=null?(valueA+valueB*sign)*radians/2:
  valueA!=null?valueA*radians:valueB!=null?valueB*radians*sign:(rawBank(a.run,p)+rawBank(b.run,q)*sign)/2;
 const nx=p.nx+sign*q.nx,nz=p.nz+sign*q.nz,norm=Math.hypot(nx,nz)||1;
 const leftLimit=Math.min(p.leftLimit,sign>0?q.leftLimit:q.rightLimit),rightLimit=Math.min(p.rightLimit,sign>0?q.rightLimit:q.leftLimit);
 const center=p.p.map((v,i)=>(v+q.p[i])/2);
 for(const [arm,bank,side,section] of [[a,shared,1,profile],[b,shared*sign,sign,sharedProfile(q,p,sign,br,ar)]]){
  arm.run[arm.end==='a'?'startBank':'endBank']=bank;
  arm.run[arm.end==='a'?'openStart':'openEnd']=true;
  arm.run[arm.end==='a'?'startSeam':'endSeam']={p:center,nx:side*nx/norm,nz:side*nz/norm,profile:section,
   original:{...arm.profile},leftLimit:side>0?leftLimit:rightLimit,rightLimit:side>0?rightLimit:leftLimit};
  const other=arm===a?b:a,next=other.run.road,wall=roadWalls(next),own=arm.run.road;
  const tunnel=profiles[next.type][3]==='tunnel',ownTunnel=profiles[own.type][3]==='tunnel';
  arm.run[arm.end==='a'?'startWalls':'endWalls']={
   tunnel:ownTunnel&&tunnel&&own.type===next.type,
   bridge:profiles[own.type][3]==='bridge'&&profiles[next.type][3]==='bridge'&&(own.type==='slabRoad')===(next.type==='slabRoad'),
   caps:[-1,1].map(s=>ownTunnel!==tunnel||
    (!tunnel&&!(s*sign<0?wall.left:wall.right))||wall.style!=='flat'||
    (next.wallThickness??0)<(own.wallThickness??0)-.001)
  };
 }
 return true;
}
function atDistance(w,s,d){
 const rows=s.rows;
 let lo=0,hi=rows.length-1;
 while(hi-lo>1){const mid=(lo+hi)>>1;if(rows[mid].d<d)lo=mid;else hi=mid;}
 const a=rows[lo],b=rows[hi],f=b.d>a.d?(d-a.d)/(b.d-a.d):0;
 return roadRow(w,s.road,s.c,a.t+(b.t-a.t)*f,d);
}
export function roadNetwork(w){
 const runs=w.roads.map(r=>sampleRoad(w,r)),byNode=new Map(),joints=[],links=new Map();
 for(const run of runs){
  if(profiles[run.road.type]?.[3]==='fence'||run.length<.05)continue;
  for(const end of ['a','b']){
   const id=run.road[end],origin=w.nodes[id],near=atDistance(w,run,end==='a'?Math.min(run.length*.4,2):run.length-Math.min(run.length*.4,2));
   const dx=near.p[0]-origin[0],dz=near.p[2]-origin[2],angle=Math.atan2(dz,dx);
   const list=byNode.get(id)??[];
   const profile=end==='a'?run.rows[0]:run.rows.at(-1);
   list.push({run,end,angle,width:profile.extent,profile});byNode.set(id,list);
  }
 }
 for(const [id,arms] of byNode){
  if(arms.length<2)continue;
  if(smoothJoin(arms,w.junctions?.[id])){
   for(const [a,b] of [arms,[arms[1],arms[0]]]){
    if(!links.has(a.run))links.set(a.run,[]);
    links.get(a.run).push({from:a.end==='a'?0:a.run.length,run:b.run,to:b.end==='a'?0:b.run.length,reverse:a.end===b.end});
   }
   continue;
  }
  const origin=w.nodes[id];
  for(const arm of arms){
   const {run,end,angle,width}=arm;
   const overlap=Math.max(...arms.filter(other=>other!==arm).map(other=>{
    const separation=Math.acos(Math.max(-1,Math.min(1,Math.cos(angle-other.angle))));
    return (width+other.width)*.5/Math.max(.35,Math.tan(separation*.5));
   }));
   const radius=w.junctions?.[id]?.radius??0;
   const reach=Math.min(run.length*.46,Math.max(.45,width*.62,overlap+.3)+radius);
   const d=end==='a'?reach:run.length-reach;
   if(end==='a')run.start=d;else run.end=d;
   arm.row=atDistance(w,run,d);
   arm.angle=Math.atan2(arm.row.p[2]-origin[2],arm.row.p[0]-origin[0]);
  }
  arms.sort((a,b)=>a.angle-b.angle);joints.push({id,origin,arms});
 }
 for(const run of runs){
  if(run.textureDirection!=null)continue;
  run.textureDirection=1;run.textureOrigin=0;
  run.textureCycles=Object.fromEntries(phasedRoadSurfaces.map(slot=>[slot,0]));
  const queue=[run];
  for(const connected of queue)for(const link of links.get(connected)??[]){
   if(link.run.textureDirection!=null)continue;
   const direction=connected.textureDirection*(link.reverse?-1:1);
   link.run.textureDirection=direction;
   link.run.textureOrigin=connected.textureOrigin+connected.textureDirection*link.from-direction*link.to;
   link.run.textureCycles=Object.fromEntries(phasedRoadSurfaces.map(slot=>{
    const previous=link.reverse&&/[LR]$/.test(slot)?slot.slice(0,-1)+(slot.endsWith('L')?'R':'L'):slot;
    const seam=connected.textureCycles[previous]+connected.textureDirection*link.from/roadTexturePeriod(connected.road,previous);
    return [slot,seam-direction*link.to/roadTexturePeriod(link.run.road,slot)];
   }));
   queue.push(link.run);
  }
 }
 const rows=new Map(runs.map(run=>[run.road.id,[
  atDistance(w,run,run.start),...run.rows.filter(row=>row.d>run.start&&row.d<run.end),atDistance(w,run,run.end)
 ].map(row=>configureRow(w,run,row))]));
 for(const {arms} of joints)for(const arm of arms)configureRow(w,arm.run,arm.row);
 return {rows,joints};
}
export function standaloneRoadRows(w,r){const run=sampleRoad(w,r);return run.rows.map(row=>configureRow(w,run,row));}
export function streetGrid(w,r){
 const run=sampleRoad(w,r),step=Math.max(w.grid,run.length/2048);
 return Array.from({length:Math.max(1,Math.ceil(run.length/step))+1},(_,i)=>atDistance(w,run,Math.min(run.length,i*step)));
}
export function streetBuildingPose(w,point,depth,snap,loose=false,cached=null){
 let best=null;
 for(const r of w.roads){
  if(profiles[r.type]?.[3]||r.type==='footpath')continue;
  const rows=cached?.get(r.id)??streetGrid(w,r);
  for(let i=1;i<rows.length;i++){
   const a=rows[i-1],b=rows[i],dx=b.p[0]-a.p[0],dz=b.p[2]-a.p[2],len=dx*dx+dz*dz;
   if(len<.001)continue;
   const t=((point[0]-a.p[0])*dx+(point[2]-a.p[2])*dz)/len;
   if(t<-.35||t>1.35)continue;
   const f=snap?.5:Math.max(0,Math.min(1,t)),p=a.p.map((v,k)=>v+(b.p[k]-v)*f),span=Math.sqrt(len);
   const nx=-dz/span,nz=dx/span,outer=a.extent+(b.extent-a.extent)*f+.5;
   const lateral=(point[0]-p[0])*nx+(point[2]-p[2])*nz,delta=Math.abs(lateral)-outer;
   if(delta< -2||delta>3*w.grid+Math.max(depth/2,3)||!loose&&Math.abs(point[1]-p[1])>3)continue;
   const side=lateral<0?-1:1,half=depth/2,lot=Math.ceil(depth/w.grid)*w.grid/2;
   const offset=outer+(snap?Math.max(lot,Math.round((delta-lot)/w.grid)*w.grid+lot):Math.max(half,delta));
   p[0]+=side*nx*offset;p[2]+=side*nz*offset;
   const error=distance(p,point)+Math.abs(p[1]-point[1])*.15;
   if(best===null||error<best.error)best={p,rot:Math.atan2(nx,nz)+(side>0?Math.PI:0),error,road:r};
  }
 }
 return best;
}

export function nativeProfileRoads(roads){
 const byNode=new Map(),authored=new Set(),queue=[];
 for(const road of roads){
  if(profiles[road.type]?.[3]==='fence')continue;
  for(const id of [road.a,road.b]){
   if(!byNode.has(id))byNode.set(id,[]);
   byNode.get(id).push(road);
  }
  const textures=Object.keys(road.materials??{});
  if(road.nodeSectionA||road.nodeSectionB||road.wallThickness>0||road.sections?.length||road.taperLength!=null||road.centerLineEnabled!=null||road.wallLeft!=null||road.wallRight!=null||road.wallStyle!=null||road.smoothJoin||road.medianType&&road.medianType!=='none'||road.bankMode&&road.bankMode!=='off'||road.bankStart!=null||road.bankEnd!=null||
   road.walkLeft===false||road.walkRight===false||road.walkHeight!=null&&road.walkHeight!==.1||road.mirrors?.walk||road.mirrors?.side||
   textures.some(key=>key==='road'||key==='centerLine'||key==='centerLane'||key==='wallL'||key==='wallR'||key==='bridgePillar'||key.startsWith('walk')||key.startsWith('side'))){
   authored.add(road.id);queue.push(road);
  }
 }
 for(const group of byNode.values()){
  if(group.length!==2)continue;
  const types=group.map(road=>profiles[road.type][3]);
  if(types[0]===types[1]||!types.some(type=>['bridge','tunnel','cut'].includes(type)))continue;
  for(const road of group)if(!authored.has(road.id)){authored.add(road.id);queue.push(road);}
 }
 const visited=new Set();
 for(const road of queue)for(const id of [road.a,road.b]){
  if(visited.has(id))continue;
  visited.add(id);
  for(const peer of byNode.get(id))if(!authored.has(peer.id)){
   authored.add(peer.id);queue.push(peer);
  }
 }
 return roads.filter(road=>!authored.has(road.id));
}
