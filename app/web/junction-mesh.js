import * as T from 'three';
import {roadEdge,walkWidthAt,roadExtentAt} from './road-layout.js';
import {finishFor,surfaceMaterial,remapUV,roadSurfaceUV,markingUV} from './materials.js';
import {roadMarkings,roadCenterLine} from './model.js';

const cross=(a,b,c)=>(b[0]-a[0])*(c[2]-a[2])-(b[2]-a[2])*(c[0]-a[0]);
function convexHull(points){
 const sorted=[...points].sort((a,b)=>a[0]-b[0]||a[2]-b[2]);
 const half=order=>{
  const result=[];
  for(const p of order){while(result.length>1&&cross(result.at(-2),result.at(-1),p)<=1e-7)result.pop();result.push(p);}
  return result.slice(0,-1);
 };
 return [...half(sorted),...half(sorted.reverse())];
}
function crosses(points){
 const n=points.length;
 for(let i=0;i<n;i++)for(let j=i+2;j<n;j++){
  if(i===0&&j===n-1)continue;
  const a=points[i],b=points[(i+1)%n],c=points[j],d=points[(j+1)%n];
  if(cross(a,b,c)*cross(a,b,d)<-1e-8&&cross(c,d,a)*cross(c,d,b)<-1e-8)return true;
 }
 return false;
}
const quad=(a,b,c,d)=>[a,b,c,c,b,d];
const outward=arm=>[arm.row.nz,0,-arm.row.nx].map(v=>v*(arm.end==='a'?1:-1));
const crossSteps=24;
function seamTrack(a,b,p,q){
 const da=outward(a),db=outward(b),arc=Math.min(
  Math.hypot(p[0]-q[0],p[2]-q[2])*.5,(Math.abs(a.row.d-(a.end==='a'?0:a.run.length))+Math.abs(b.row.d-(b.end==='a'?0:b.run.length)))*.52);
 const c=[p,p.map((v,i)=>v-da[i]*arc),q.map((v,i)=>v-db[i]*arc),q];
 return Array.from({length:crossSteps+1},(_,j)=>{
  const t=j/crossSteps,s=1-t;return p.map((v,i)=>s**3*v+3*s*s*t*c[1][i]+3*s*t*t*c[2][i]+t**3*q[i]);
 });
}
function joinStrips(a,b){
 return a.slice(1).flatMap((point,i)=>quad(a[i],point,b[i],b[i+1]));
}
function makeMesh(points,material,config,slot,uv=null){
 const cleaned=[];
 for(let i=0;i<points.length;i+=3){
  const [a,b,c]=points.slice(i,i+3);
  const p=new T.Vector3(...b).sub(new T.Vector3(...a)),q=new T.Vector3(...c).sub(new T.Vector3(...a));
  if(p.cross(q).lengthSq()>1e-13)cleaned.push(a,b,c);
 }
 const geom=new T.BufferGeometry();
 geom.setAttribute('position',new T.Float32BufferAttribute(cleaned.flat(),3));
 if(config)geom.setAttribute('uv',new T.Float32BufferAttribute(cleaned.flatMap(([x,,z])=>uv?uv(x,z):remapUV(x/4,z/4,config)),2));
 geom.computeVertexNormals();
 const mesh=new T.Mesh(geom,material);mesh.receiveShadow=true;mesh.userData.slot=slot;return mesh;
}
export function junctionMesh(world,junction){
 const model=new T.Group(),members=junction.arms.map(arm=>arm.run.road.id);
 model.name=(junction.arms.length===2?'Road_Join_':'Road_Junction_')+junction.id;
 model.userData={layer:'roads',junction:junction.id,branch:junction.arms.length>=3,roads:members,kind:'road',id:members[0]};
 function section(arm,side){
  const {row,run,end}=arm,road=run.road,sign=side*(end==='a'?1:-1);
  const point=(offset,height)=>roadEdge(world,road,row,sign*offset,height);
  const width=walkWidthAt(row,sign),inner=point(row.half,0),step=width?row.walkHeight:0;
  return {inner,top:point(row.half,step),walk:point(row.half+width,step),
   outer:point(roadExtentAt(row,sign),row.side?.04:step),sign};
 }
 const mouths=junction.arms.map(arm=>({arm,right:section(arm,-1),left:section(arm,1)}));
 let contour=mouths.flatMap(m=>[m.right.inner,m.left.inner]),seams=null;
 if(mouths.length===2){
  const links=mouths.map((a,i)=>{
   const b=mouths[(i+1)%2];
   return Object.fromEntries(['inner','top','walk','outer'].map(key=>[key,seamTrack(a.arm,b.arm,a.left[key],b.right[key])]));
  });
  const rounded=links.flatMap(link=>link.inner);
  if(!crosses(rounded)){contour=rounded;seams=links;}
 }
 const clean=!crosses(contour);
 if(!clean)contour=convexHull(contour);
 const triangles=T.ShapeUtils.triangulateShape(contour.map(([x,,z])=>new T.Vector2(x,z)),[]);
 if(!triangles.length)return model;
 const {row,run}=mouths[0].arm,main=run.road,config=finishFor(world,main,'road');
 const uv=(x,z)=>{
  const px=x-row.p[0],pz=z-row.p[2];
  return roadSurfaceUV(config,row,px*row.nx+pz*row.nz,row.d+px*row.nz-pz*row.nx,main);
 };
 const roadMaterial=surfaceMaterial(world,main,'road');
 model.add(makeMesh(triangles.flatMap(ids=>ids.map(i=>contour[i])),roadMaterial,config,'road',uv));
 if(!clean)return model;
 for(let i=0;i<mouths.length;i++){
  const a=mouths[i].left,b=mouths[(i+1)%mouths.length].right;
  const seam=seams?.[i],road=mouths[i].arm.run.road,suffix=a.sign<0?'L':'R';
  for(const [slot,keys] of [['walk'+suffix,[['inner','top'],['top','walk']]],['side'+suffix,[['walk','outer']]]]){
   const points=keys.flatMap(([l,r])=>seam?joinStrips(seam[l],seam[r]):quad(a[l],b[l],a[r],b[r]));
   const mesh=makeMesh(points,surfaceMaterial(world,road,slot),finishFor(world,road,slot),slot);
   if(mesh.geometry.attributes.position.count)model.add(mesh);else mesh.geometry.dispose();
  }
 }
 const settings=world.junctions?.[junction.id]??{};
 const paint=(points,color)=>{
  if(!points.length)return;
  const mesh=makeMesh(points,new T.MeshBasicMaterial({color,side:T.DoubleSide,polygonOffset:true,polygonOffsetFactor:-1}),null,'line');
  mesh.userData.ownMaterial=true;model.add(mesh);
 };
 if(mouths.length===2){
  const [a,b]=junction.arms,sa=a.end==='a'?1:-1,sb=b.end==='a'?-1:1;
  const bands=(arm,sign)=>{
   const {row,run}=arm,center=row.medianLeft,marks=new Map();
   const style=roadCenterLine(run.road);
   if(style!=='none'&&(row.median||row.back>.02&&row.lanes-row.back>.02)){
    const half=(run.road.centerLineWidth??(style==='double'?.126:.166))/2;
    const set=(key,offset)=>marks.set(key,{offset,width:half,h:.042,center:true,dashed:style==='dashed'});
    if(row.median)for(const side of [-1,1])set('median'+side,side*sign<0?center-half:center+row.median+half);
    else if(style==='double')for(const side of [-1,1])set('center'+side,center+side*sign*(half+.1));
    else set('center0',center);
   }
   if(roadMarkings(run.road))for(const side of [-1,1]){
    marks.set('edge'+side,{offset:side*sign*(row.half-.23),width:.068,h:.034});
    const left=side*sign<0,count=left?row.back:row.lanes-row.back;
    for(let lane=1;lane<count-.01;lane++)marks.set('lane'+side+'/'+lane,{offset:center+(left?0:row.median)+side*sign*lane*row.lane,width:.07,dashed:true});
   }
   return marks;
  };
  const aa=bands(a,sa),bb=bands(b,sb),white=[],centers=new Map();
  for(const [key,l] of aa){
   const r=bb.get(key);if(!r)continue;
   const edge=(arm,mark,side)=>roadEdge(world,arm.run.road,arm.row,mark.offset+side*mark.width,mark.h??.04);
   const rails=[-1,1].map(side=>{
    const p=edge(a,l,side*sa),q=edge(b,r,side*sb);
    return seams?seamTrack(a,b,p,q):Array.from({length:crossSteps+1},(_,i)=>p.map((v,k)=>v+(q[k]-v)*i/crossSteps));
   });
   let previous=rails.map(points=>points[0]),distance=a.row.d;
   for(let i=1;i<=crossSteps;i++){
    const next=rails.map(points=>points[i]),d=Math.hypot(next[0][0]-previous[0][0],next[0][2]-previous[0][2]);
    if(!(l.dashed||r.dashed)||Math.floor((distance-sa*d/2)/4)%2===0){
     const points=quad(...previous,...next);
     if(l.center){
      const first=i<=crossSteps/2,road=(first?a:b).run.road;
      if(!centers.has(road))centers.set(road,{points:[],uv:[],config:finishFor(world,road,'centerLine')});
      const batch=centers.get(road),span=2*(first?l:r).width;
      const start=first?distance:b.row.d+sb*d*(crossSteps-i+1),finish=start-(first?sa:sb)*d;
      batch.points.push(...points.flat());
      for(const [u,v] of [[0,start],[span,start],[0,finish],[0,finish],[span,start],[span,finish]])
       batch.uv.push(...markingUV(batch.config,u,span,v));
     }else white.push(...points);
    }
    distance-=sa*d;previous=next;
   }
  }
  paint(white,'#e6e3d7');
  for(const [road,{points,uv}] of centers){
   const geometry=new T.BufferGeometry();geometry.setAttribute('position',new T.Float32BufferAttribute(points,3));
   geometry.setAttribute('uv',new T.Float32BufferAttribute(uv,2));geometry.computeVertexNormals();
   const mesh=new T.Mesh(geometry,surfaceMaterial(world,road,'centerLine'));mesh.userData={slot:'centerLine',road:road.id};model.add(mesh);
  }
 }else if(mouths.length>=3){
  const bars=[];
  for(const {arm} of mouths){
   const {row,run,end}=arm,direction=outward(arm),entries=settings.arms?.[run.road.id]??{};
   const crosswalk=entries.crosswalk??settings.crosswalk??false,stop=entries.control??settings.control??'none';
   const mark=(u,v,along,width)=>{
    const vertex=(offset,advance)=>roadEdge(world,run.road,row,offset,.045).map((x,i)=>x+direction[i]*advance);
    bars.push(...quad(vertex(u,along),vertex(v,along),vertex(u,along+width),vertex(v,along+width)));
   };
   if(crosswalk)for(let x=-row.half+.35;x<row.half-.55;x+=.84)mark(x,Math.min(x+.46,row.half-.24),-.8,.72);
   const [lo,hi]=end==='a'?[-row.half+.25,row.medianLeft-.15]:[row.medianLeft+row.median+.15,row.half-.25];
   if(hi>lo&&entries.turns){
    const center=(lo+hi)/2,distance=crosswalk?2.8:2.3,arrow=(x,z)=>roadEdge(world,run.road,row,center+x,.047)
     .map((p,i)=>p+direction[i]*z);
    for(const [turn,offset] of [['left',end==='a'?1:-1],['straight',0],['right',end==='a'?-1:1],['uturn',end==='a'?1.45:-1.45]]){
     if(!(entries.turns[turn]??turn!=='uturn'))continue;
     const z=distance+Math.abs(offset)*.18,side=offset*Math.min(.96,(hi-lo)/3);
     if(offset===0)bars.push(...quad(arrow(-.095,z+1.15),arrow(.095,z+1.15),arrow(-.095,z+.12),arrow(.095,z+.12)),
      arrow(-.28,z+.35),arrow(.28,z+.35),arrow(0,z-.1));
     else bars.push(...quad(arrow(side,z+.27),arrow(side,z+.43),arrow(0,z+.27),arrow(0,z+.43)),
      arrow(side*.7,z+.07),arrow(side*1.18,z+.35),arrow(side*.7,z+.65));
    }
   }
   if(stop==='none'||stop==='priority')continue;
   if(hi>lo)mark(lo,hi,crosswalk?.38:-.15,.28);
   const p=roadEdge(world,run.road,row,(end==='a'?-1:1)*(row.extent+.32));
   const add=(geometry,color,dy)=>{
    const object=new T.Mesh(geometry,new T.MeshBasicMaterial({color}));
    object.position.set(p[0],p[1]+dy,p[2]);object.userData={ownMaterial:true,slot:'control'};model.add(object);return object;
   };
   const h=stop==='signal'?3:2;
   add(new T.CylinderGeometry(.045,.06,h,8),'#595e59',h/2);
   if(stop==='signal'){
    add(new T.BoxGeometry(.28,.77,.24),'#2e3535',3).rotation.y=Math.atan2(direction[0],direction[2]);
    ['#df4c39','#db9d40','#5ca96c'].forEach((c,i)=>{
     const light=add(new T.SphereGeometry(.07,8,6),c,3.23-i*.22);
     light.position.x+=direction[0]*.13;light.position.z+=direction[2]*.13;
    });
   }else{
    const sign=add(new T.CylinderGeometry(.25,.25,.045,stop==='stop'?8:3),stop==='stop'?'#be3933':'#e5ba5a',2.12);
    sign.quaternion.setFromUnitVectors(new T.Vector3(0,1,0),new T.Vector3(...direction));
   }
  }
  paint(bars,'#e6e3d7');
 }
 return model;
}
