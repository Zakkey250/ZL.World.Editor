import * as T from 'three';

const normal=(a,b,c)=>new T.Vector3().fromArray(b).sub(new T.Vector3().fromArray(a))
 .cross(new T.Vector3().fromArray(c).sub(new T.Vector3().fromArray(a)));

let lastContactInput,lastContactTriangles;
export function contactTriangles(entry){
 const {points,kind}=entry;
 // Older projects retain their original triangulation and wall elevations.
 if(entry.builder==='frs'){
  const input=JSON.stringify({contact:entry.tool??kind,points,height:entry.height,twoSided:entry.twoSided});
  if(input===lastContactInput)return lastContactTriangles;
  const host=globalThis.chrome?.webview?.hostObjects?.sync;
  if(!host)return [];
  const result=JSON.parse(host.frsRoadBuilder.Build(input));
  if(result.error)throw Error(result.error);
  lastContactInput=input;lastContactTriangles=result.triangles;
  return result.triangles;
 }
 if(kind==='wall'){
  const result=[];
  for(let i=1;i<points.length;i++){
   const a=points[i-1],b=points[i],top=p=>[p[0],p[1]+entry.height,p[2]];
   result.push(a,b,top(b),a,top(b),top(a));
   if(entry.twoSided)result.push(a,top(b),b,a,top(a),top(b));
  }
  return result;
 }
 if(points.length<3)return [];
 const faces=T.ShapeUtils.triangulateShape(points.map(p=>new T.Vector2(p[0],p[2])),[]);
 return faces.flatMap(([a,b,c])=>normal(points[a],points[b],points[c]).y>=0?
  [points[a],points[b],points[c]]:[points[a],points[c],points[b]]);
}

export function placedContacts(view){
 const direct=(view.world.contacts??[]).map(entry=>({...entry,triangles:contactTriangles(entry)}));
 const bound=(view.world.contactBindings??[]).map(entry=>({...entry,triangles:view.meshEdges(entry.target)}));
 return [...direct,...bound].filter(entry=>entry.triangles.length);
}

// Used both by the game exporter and the contact overlay on the generated road network.
export function roadContactMaterial(mesh,fences){
 const slot=mesh.userData.slot;
 if(mesh.userData.contact===false)return null;
 if(mesh.userData.contact)return mesh.userData.contact;
 if(slot==='road'||slot==='centerLane'||slot==='zebra')return 'asphalt';
 if(/^(ground|walk|side|tunnel)/.test(slot))return 'ground';
 if(['wall','wallL','wallR'].includes(slot)||slot==='line'&&fences.has(mesh.parent?.userData.id))return 'wall';
 return null;
}

export function showRoadContacts(view,fences,filter){
 const v=new T.Vector3();
 view.roads.updateWorldMatrix(true,true);
 view.roads.traverse(mesh=>{
  if(!mesh.isMesh)return;
  const material=roadContactMaterial(mesh,fences);
  if(!material)return;
  const g=mesh.geometry,p=g.attributes.position,index=g.index;
  const floor=[],walls=[];
  for(let i=0;i<(index?.count??p.count);i+=3){
   const points=[0,1,2].map(j=>v.fromBufferAttribute(p,index?index.getX(i+j):i+j).applyMatrix4(mesh.matrixWorld).toArray());
   const n=normal(...points),wall=Math.abs(n.y)<.45*n.length();
   if(!wall&&material==='wall'||!n.lengthSq())continue;
   (wall?walls:floor).push(...points);
  }
  if(filter!=='wall'&&floor.length)view.outlineTriangles(floor,'#88dc9a',true);
  if(filter!=='floor'&&walls.length)view.outlineTriangles(walls,'#e99e68',true);
 });
}

export function contactMesh(entry){
 const geometry=new T.BufferGeometry();
 geometry.setAttribute('position',new T.Float32BufferAttribute(entry.triangles.flat(),3));
 const mesh=new T.Mesh(geometry,new T.MeshBasicMaterial({side:T.DoubleSide}));
 mesh.userData={zlCollisionOnly:true,zlCollision:entry.kind==='wall'?'wall':entry.surface??'ground'};
 return mesh;
}
