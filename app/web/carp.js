import * as T from 'three';
import {cubic,mix,distance,length3} from './model.js';
export const CARP={decision:1,noTraffic:2,intersection:8,entrance:16,copsXor:32,oneWay:64,curved:256,
 endInverted:512,startInverted:1024};
export function draftFlags(curved,wiring,criterion){
 return (curved?CARP.curved:0)|(wiring==='race'?CARP.noTraffic:criterion?CARP.oneWay:0);
}
const add=(a,b)=>a.map((v,i)=>v+b[i]),sub=(a,b)=>a.map((v,i)=>v-b[i]);
export const routeFlags=(w,n,i)=>w.routePermissions?.[i]??n.routeFlags[i];

export function nodeAt(w,n,i){return n?.speeds?.length?w.routePositions?.[i]??n.nodes[i]:w.nativeEdits[i]??n?.nodes[i];}
export function edgeAt(w,n,i){
 const [a,b]=n.edges[i],p=nodeAt(w,n,a),q=nodeAt(w,n,b),link=n.links?.[i],patch=w.carpEdits?.[i];
 const flags=patch?.flags??link?.flags??0;
 let c1=patch?.c1??(link?.c1?add(p,sub(link.c1,n.nodes[a])):mix(p,q,1/3));
 let c2=patch?.c2??(link?.c2?add(q,sub(link.c2,n.nodes[b])):mix(p,q,2/3));
 if(!(flags&CARP.curved)||n.speeds.length){c1=mix(p,q,1/3);c2=mix(p,q,2/3);}
 return {control:[p,c1,c2,q],flags,a,b,road:link?.road??-1,id:i,kind:'carpEdge',source:link};
}
export function draftEdge(w,n,r){
 const p=Array.isArray(r.a)?r.a:nodeAt(w,n,r.a),q=Array.isArray(r.b)?r.b:nodeAt(w,n,r.b);
 if(!p||!q)return null;
 const curve=(r.flags&CARP.curved)!==0;
 return {...r,kind:'carpDraft',control:[p,curve?r.c1:mix(p,q,1/3),curve?r.c2:mix(p,q,2/3),q]};
}
export function pathsFor(w,n){
 return [...(n?.edges.map((_,i)=>edgeAt(w,n,i))??[]),...(w.carpDrafts??[]).map(r=>draftEdge(w,n,r)).filter(Boolean)];
}
const trafficPaths=new WeakMap();
export function criterionLanes(n){
 if(!n?.criterionTraffic?.length)return [];
 if(!trafficPaths.has(n))trafficPaths.set(n,n.criterionTraffic.map((lane,id)=>{
  const points=lane.points.map(([x,y,z])=>[x,y+.065,z]),stations=[0];
  for(let i=1;i<points.length;i++)stations.push(stations[i-1]+length3(points[i-1],points[i]));
  return {kind:'criterionLane',id,points,stations,flags:CARP.oneWay,source:{length:stations.at(-1)},lane};
 }));
 return trafficPaths.get(n);
}
function criterionPosition(edge,t){
 const {points,stations}=edge,d=Math.max(0,Math.min(t,1))*edge.source.length;
 let lo=0,hi=stations.length-1;
 while(hi-lo>1){const mid=(lo+hi)>>1;if(stations[mid]<d)lo=mid;else hi=mid;}
 const span=stations[hi]-stations[lo];
 return mix(points[lo],points[hi],span>0?(d-stations[lo])/span:0);
}
export function curvePoints(edge,scale=1){
 if(edge.kind==='criterionLane')return edge.points;
 const c=edge.control,len=c.slice(1).reduce((sum,p,i)=>sum+length3(p,c[i]),0);
 const steps=(edge.flags&CARP.curved)?Math.max(6,Math.min(96,Math.ceil(len/(3*scale)))):1;
 return Array.from({length:steps+1},(_,i)=>cubic(c,i/steps));
}
function zones(w,n,node,flip){
 if(n?.routeLanes?.[node]){
  const flags=routeFlags(w,n,node);
  return n.routeLanes[node].map((lanes,i)=>flags&(1<<(26-i))?lanes:[]);
 }
 const id=w.carpProfiles?.[node]??n?.nodeProfiles?.[node];
 const p=n?.profiles?.[id];
 if(!p)return [[-1.9],[1.9]];
 const lanes=[[],[]];
 for(let i=0;i<p.lanes.length;i++){
  const lane=p.lanes[i];
  if(lane.type!==1)continue;
  const side=(i<p.middle?-1:1)*(flip?-1:1);
  lanes[side<0?0:1].push(side*Math.abs(lane.offset));
 }
 return lanes.map(lane=>lane.sort((a,b)=>Math.abs(a)-Math.abs(b)));
}
export function directions(w,n,edge){
 if(edge.kind==='criterionLane')return [{sign:1}];
 if(edge.kind==='carpEdge'&&Array.isArray(n?.criterionTraffic))return [];
 if(edge.flags&CARP.noTraffic)return [];
 const chosen=edge.kind==='carpDraft'&&edge.profile>=0?n?.profiles[edge.profile]:null;
 const fromProfile=side=>chosen?.lanes.flatMap((lane,i)=>lane.type===1&&((i<chosen.middle)===(side<0))?[side*Math.abs(lane.offset)]:[])??[];
 const zw=Array.isArray(edge.a)&&chosen?[fromProfile(-1),fromProfile(1)]:zones(w,n,edge.a,edge.flags&CARP.startInverted);
 const ze=Array.isArray(edge.b)&&chosen?[fromProfile(-1),fromProfile(1)]:zones(w,n,edge.b,edge.flags&CARP.endInverted);
 const result=[];
 for(const [side,sign] of [[0,-1],[1,1]]){
  if(sign<0&&(edge.flags&CARP.oneWay))continue;
  const a=zw[side],b=ze[side],count=Math.min(a.length,b.length);
  for(let i=0;i<count;i++)result.push({sign,start:a[i],end:b[i]});
 }
 return result;
}
export function lanePosition(edge,lane,t){
 if(edge.kind==='criterionLane')return criterionPosition(edge,t);
 const p=cubic(edge.control,t),a=cubic(edge.control,Math.max(0,t-.002)),b=cubic(edge.control,Math.min(1,t+.002));
 const dx=b[0]-a[0],dz=b[2]-a[2],len=Math.hypot(dx,dz)||1;
 const d=lane.start+(lane.end-lane.start)*t;
 return [p[0]-dz*d/len,p[1]+.045,p[2]+dx*d/len];
}
export function renderCarp(group,w,n,overlay,edges=pathsFor(w,n),includeAuthored=true){
 const race=[],positive=[],negative=[];
 if(overlay.race)for(const path of w.paths)for(let i=1;i<path.length;i++)race.push(...path[i-1],...path[i]);
 const emit=(buffer,a,b)=>buffer.push(...a,...b);
 function arrow(buffer,a,q){
  const dx=q[0]-a[0],dz=q[2]-a[2],length=Math.hypot(dx,dz);
  if(length<.02)return;
  const x=dx/length,z=dz/length;
  emit(buffer,[a[0]-x*.9+z*.45,a[1],a[2]-z*.9-x*.45],a);
  emit(buffer,[a[0]-x*.9-z*.45,a[1],a[2]-z*.9+x*.45],a);
 }
 const pick=[];
 const traffic=overlay.traffic&&includeAuthored?criterionLanes(n):[];
 for(const edge of [...traffic,...edges]){
  const authored=edge.kind==='criterionLane';
  const showRace=overlay.race&&!authored;
  const lanes=overlay.traffic?directions(w,n,edge):[];
  if(!showRace&&!lanes.length)continue;
  const points=curvePoints(edge),paths=[];
  if(showRace||authored||!overlay.lanes){
   // Raise route centers above the surface without shifting the traffic lanes.
   const line=showRace?points.map(([x,y,z])=>[x,y+.14,z]):points;
   const buffer=showRace?race:positive;
   paths.push(line);
   for(let i=1;i<line.length;i++)emit(buffer,line[i-1],line[i]);
  }
  if(authored&&overlay.lanes){
   const span=edge.source.length,count=Math.max(1,Math.ceil(span/26));
   for(let i=0;i<count;i++){
    const t=(i+.5)/count,step=Math.min(.3,1/Math.max(.4,span));
    arrow(positive,criterionPosition(edge,t),criterionPosition(edge,t+step));
   }
  }
  for(const lane of overlay.lanes&&!authored?lanes:[]){
   const line=lane.sign>0?positive:negative,count=points.length-1;
   const path=points.map((_,i)=>lanePosition(edge,lane,i/count));paths.push(path);
   for(let i=1;i<=count;i++)emit(line,path[i-1],path[i]);
   arrow(line,lanePosition(edge,lane,.54),lanePosition(edge,lane,.54+.03*lane.sign));
  }
  let x0=Infinity,z0=Infinity,x1=-Infinity,z1=-Infinity;
  for(const path of paths)for(const [x,,z] of path){x0=Math.min(x0,x);z0=Math.min(z0,z);x1=Math.max(x1,x);z1=Math.max(z1,z);}
  pick.push({edge,paths,bounds:[x0,z0,x1,z1]});
 }
 function line(array,color,opacity){
  if(!array.length)return;
  const g=new T.BufferGeometry();g.setAttribute('position',new T.Float32BufferAttribute(array,3));
  const mesh=new T.LineSegments(g,new T.LineBasicMaterial({color,opacity,transparent:opacity<1,depthTest:!overlay.xray,depthWrite:false}));
  mesh.userData.ownMaterial=true;mesh.renderOrder=5;group.add(mesh);
 }
 line(race,'#f1d379',.88);line(positive,'#59bbed',.92);line(negative,'#d298ed',.92);
 return pick;
}
export class TrafficPreview {
 constructor(view){
  this.view=view;this.root=new T.Group();view.scene.add(this.root);this.enabled=false;
  const geometry=new T.BoxGeometry(1.7,1,3.8),material=new T.MeshStandardMaterial({color:'#dde2dd',roughness:.75});
  this.cars=Array.from({length:24},(_,i)=>{
   const body=new T.Mesh(geometry,material);
   body.position.y=.65;
   const car=new T.Group();car.add(body);car.visible=false;this.root.add(car);return car;
  });
  this.next=0;
 }
 rebuild(w,n,linkedWorlds=[]){
  this.w=w;this.n=n;this.paths=pathsFor(w,n);
  const trafficSets=[[n,null],...Array.from(linkedWorlds,linked=>[linked.source.routes,linked.root])];
  this.authored=trafficSets.flatMap(([network,root])=>{
   const routes=criterionLanes(network).map(edge=>({edge,lane:{sign:1},root,successors:[]}));
   for(const route of routes)route.successors=route.edge.lane.next.map(i=>routes[i]);
   return routes;
  });
  const nodes=new Map();
  for(const edge of this.paths)for(const lane of directions(w,n,edge)){
   const key=lane.sign>0?edge.a:edge.b;
   const id=typeof key==='number'?String(key):key.join('|');
   if(!nodes.has(id))nodes.set(id,[]);
   nodes.get(id).push({edge,lane,id});
  }
  this.links=nodes;this.spawnRoutes=[...this.authored,...nodes.values()].flat();
  this.cars.forEach(car=>{car.visible=false;delete car.userData.route;});
  this.splices=new Map();
  for(const [a,b,from,to,type] of n?.routeSplices??[]){
   if(type!==2&&type!==4)continue;
   const key=a+'|'+from,targets=nodes.get(String(b))?.filter(item=>item.lane.sign===to)??[];
   this.splices.set(key,[...(this.splices.get(key)??[]),...targets]);
  }
 }
 tick(time){
  this.root.visible=this.enabled;
  if(!this.enabled||!this.spawnRoutes?.length)return false;
  const focus=this.view.focus.toArray();
  const transform=(r,p)=>r.root?r.root.localToWorld(new T.Vector3(...p)).toArray():p;
  if(time>=this.next){
   this.next=time+.8;
   const near=this.spawnRoutes.filter(r=>(!r.root||r.root.visible)&&
    distance(transform(r,r.edge.points?.[0]??r.edge.control[0]),focus)<350);
   this.cars.forEach((car,i)=>{
    if(car.userData.route&&distance(car.position.toArray(),focus)<480)return;
    const route=near[(i*47)%near.length];car.visible=Boolean(route);car.userData.route=route;
    car.userData.start=time-i*.36;
   });
  }
  for(const car of this.cars){
   const r=car.userData.route;if(!r)continue;
   if(r.root&&!r.root.visible){car.visible=false;delete car.userData.route;continue;}
   const edge=this.previewPaths?.find(path=>path.kind===r.edge.kind&&path.id===r.edge.id)??r.edge;
   const span=(edge.source?.length??Math.max(1,length3(edge.control[0],edge.control[3])))*(r.root?.scale.x??1);
   const speed=Math.min(34,Math.max(2,(r.edge.speed??48)/3.6));
   let t=(time-car.userData.start)*speed/Math.max(.4,span);
   if(t>1){
    if(r.successors){
     if(!r.successors.length){car.visible=false;delete car.userData.route;continue;}
     car.userData.route=r.successors[Math.floor(time*1000)%r.successors.length];car.userData.start=time;continue;
    }
    const e=r.lane.sign>0?r.edge.b:r.edge.a,key=typeof e==='number'?String(e):e.join('|');
    const sameRoute=this.links.get(key)?.filter(v=>v.edge!==r.edge)??[];
    const list=[...sameRoute,...(this.splices.get(key+'|'+r.lane.sign)??[])];
    if(!list.length){car.visible=false;delete car.userData.route;continue;}
    car.userData.route=list[Math.floor(time*1000)%list.length];car.userData.start=time;continue;
   }
   t=r.lane.sign>0?t:1-t;
   const p=transform(r,lanePosition(edge,r.lane,t)),q=transform(r,lanePosition(edge,r.lane,Math.min(1,Math.max(0,t+.012*r.lane.sign))));
   car.visible=true;car.position.fromArray(p);car.rotation.y=Math.atan2(q[0]-p[0],q[2]-p[2]);
  }
  return true;
 }
}
