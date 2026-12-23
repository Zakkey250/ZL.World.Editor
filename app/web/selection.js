import * as T from 'three';
import {remapUV} from './materials.js';

const quantized=(x,y,z)=>[x,y,z].map(v=>Math.round(v*1000)).join(',');

export function connectedFaces(geometry,seeds){
 const index=geometry.index, positions=geometry.attributes.position;
 const count=index?index.count:positions.count;
 const coords=Array.from({length:positions.count},(_,i)=>quantized(positions.getX(i),positions.getY(i),positions.getZ(i)));
 const edgeMap=new Map(), faceEdges=[];
 for(let i=0;i<count;i+=3){
  const vertices=[0,1,2].map(j=>coords[index?index.getX(i+j):i+j]);
  const keys=vertices.map((v,j)=>[v,vertices[(j+1)%3]].sort().join('/'));
  faceEdges.push(keys);
  for(const key of keys){if(!edgeMap.has(key))edgeMap.set(key,[]);edgeMap.get(key).push(i/3);}
 }
 const pending=typeof seeds==='number'?[seeds]:[...seeds],selected=new Set(pending);
 while(pending.length){
  for(const edge of faceEdges[pending.pop()]??[]){
   for(const neighbor of edgeMap.get(edge)??[])if(!selected.has(neighbor)){
    selected.add(neighbor);pending.push(neighbor);
   }
   edgeMap.delete(edge);
  }
 }
 return [...selected].sort((a,b)=>a-b);
}

export function facesInFrustum(mesh,projection,{firstOnly=false,contained=false,faceMap=null}={}){
 const g=mesh.geometry,p=g.attributes.position,index=g.index;
 if(!p?.count)return [];
 const frustum=new T.Frustum().setFromProjectionMatrix(projection.clone().multiply(mesh.matrixWorld));
 if(!g.boundingBox)g.computeBoundingBox();
 if(!frustum.intersectsBox(g.boundingBox))return [];
 const count=index?.count??p.count,materials=Array.isArray(mesh.material)?mesh.material:null;
 const groups=materials?g.groups.filter(group=>materials[group.materialIndex]?.visible):[{start:0,count}];
 const triangle=Array.from({length:3},()=>new T.Vector3()),result=[];
 const outside=contained&&faceMap?new Set():null;
 const start=g.drawRange.start,end=Math.min(start+g.drawRange.count,count);
 for(const group of groups)for(let i=Math.max(group.start,start);i+2<Math.min(group.start+group.count,end);i+=3){
  for(let j=0;j<3;j++)triangle[j].fromBufferAttribute(p,index?index.getX(i+j):i+j);
  if(contained){
   const face=i/3;
   if(triangle.every(point=>frustum.containsPoint(point)))result.push(face);
   else if(outside)outside.add(faceMap[face]??face);
   continue;
  }
  let rejected=false,clip=false;
  for(const plane of frustum.planes){
   const a=plane.distanceToPoint(triangle[0]),b=plane.distanceToPoint(triangle[1]),c=plane.distanceToPoint(triangle[2]);
   if(a<0&&b<0&&c<0){rejected=true;break;}
   clip||=a<0||b<0||c<0;
  }
  if(rejected)continue;
  let polygon=triangle;
  if(clip)for(const plane of frustum.planes){
   const distances=polygon.map(point=>plane.distanceToPoint(point));
   if(distances.every(d=>d>=0))continue;
   polygon=polygon.flatMap((point,j)=>{
    const next=(j+1)%polygon.length,a=distances[j],b=distances[next];
    if((a>=0)===(b>=0))return a>=0?[point]:[];
    const crossing=point.clone().lerp(polygon[next],a/(a-b));
    return a>=0?[point,crossing]:[crossing];
   });
   if(!polygon.length)break;
  }
  if(polygon.length){
   result.push(i/3);
   if(firstOnly)return result;
  }
 }
 // Editing one source face also affects any other visible fragments of that face.
 return outside?result.filter(face=>!outside.has(faceMap[face]??face)):result;
}

export function selectionKey(item){
 if(item.kind==='meshPart')return item.key+':'+(item.faces?.join(',')??'all');
 return item.kind+':'+item.id;
}

export function patchGeometry(geometry,patches,worldFromLocal=null){
 const index=geometry.index,position=geometry.attributes.position,uv=geometry.attributes.uv;
 const color=geometry.attributes.color,vertices=[],uvs=[],colors=[],faceMap=[],assignments=[];
 const point=new T.Vector3(),planePoint=new T.Vector3();
 const localFromWorld=worldFromLocal?.clone().invert();
 const faceCount=(index?index.count:position.count)/3;
 const resolved=patches.map(p=>{
  const transform=p.matrix?new T.Matrix4().fromArray(p.matrix):null;
  if(transform&&p.local&&worldFromLocal)transform.premultiply(worldFromLocal).multiply(localFromWorld);
  const plane=p.cut?.normal?new T.Plane(new T.Vector3(...p.cut.normal),p.cut.constant):null;
  if(plane&&worldFromLocal)plane.applyMatrix4(worldFromLocal);
  return {...p,set:p.faces?new Set(p.faces):null,transform,plane};
 });
 for(let face=0;face<faceCount;face++){
  const actions=resolved.filter(p=>!p.set||p.set.has(face));
  if(actions.some(p=>p.remove||p.hidden))continue;
  const painted=actions.findLast(p=>p.surface)?.surface;
  let points=[0,1,2].map(i=>{
   const at=index?index.getX(face*3+i):face*3+i;
   point.fromBufferAttribute(position,at);
   if(worldFromLocal)point.applyMatrix4(worldFromLocal);
   return {p:point.clone(),u:uv?.getX(at)??0,v:uv?.getY(at)??0,
    color:color?[color.getX(at),color.getY(at),color.getZ(at)]:null};
  });
  for(const action of actions){
   if(action.transform)points.forEach(vertex=>vertex.p.applyMatrix4(action.transform));
   if(action.cut){
    const {axis,distance,keep}=action.cut;
    const dist=action.plane?vertex=>action.plane.distanceToPoint(vertex.p):
     vertex=>(vertex.p.getComponent(axis)-distance)*keep;
    points=points.flatMap((a,i)=>{
     const b=points[(i+1)%points.length], da=dist(a),db=dist(b);
     const inside=da>=-.0001, other=db>=-.0001;
     if(inside===other)return inside?[a]:[];
     const t=da/(da-db);
     planePoint.copy(a.p).lerp(b.p,t);
     const midpoint={p:planePoint.clone(),u:a.u+(b.u-a.u)*t,v:a.v+(b.v-a.v)*t,
      color:a.color?.map((value,i)=>value+(b.color[i]-value)*t)};
     return inside?[a,midpoint]:[midpoint];
    });
   }
   if(!points.length)break;
  }
  for(let i=1;i+1<points.length;i++){
   for(const vertex of [points[0],points[i],points[i+1]]){
    const {p,u,v}=vertex;
    if(localFromWorld) point.copy(p).applyMatrix4(localFromWorld);
    vertices.push(...(localFromWorld?point:p));uvs.push(...(painted?remapUV(u,v,painted):[u,v]));
    if(vertex.color)colors.push(...vertex.color);
   }
   faceMap.push(face);
   assignments.push(painted?.texture??null);
  }
 }
 const result=new T.BufferGeometry();
 result.setAttribute('position',new T.Float32BufferAttribute(vertices,3));
 result.setAttribute('uv',new T.Float32BufferAttribute(uvs,2));
 if(color)result.setAttribute('color',new T.Float32BufferAttribute(colors,3));
 if(geometry.attributes.normal||assignments.some(Boolean))result.computeVertexNormals();
 result.computeBoundingSphere();
 return {result,faceMap,assignments};
}

export function editTransform(center,translation=[0,0,0],rotation=0,factor=1){
 const angles=Array.isArray(rotation)?rotation:[0,rotation,0];
 const spin=new T.Matrix4().makeRotationFromEuler(new T.Euler(...angles,'YXZ'));
 spin.multiply(new T.Matrix4().makeScale(factor,factor,factor));
 spin.multiply(new T.Matrix4().makeTranslation(...center.map(v=>-v)));
 return new T.Matrix4().makeTranslation(...center.map((v,i)=>v+translation[i])).multiply(spin);
}
