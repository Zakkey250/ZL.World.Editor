import * as T from 'three';
import {curvePoints,draftEdge,edgeAt} from './carp.js';
import {roadPosition} from './model.js';
import {contactTriangles} from './contacts.js';

export class LayerHighlight {
 constructor(view){
  this.view=view;this.group=new T.Group();view.scene.add(this.group);
  this.material=new T.LineBasicMaterial({color:0x49ffdf,transparent:true,opacity:.94,depthTest:false,depthWrite:false});
 }
 clear(){
  for(const child of this.group.children)child.geometry.dispose();
  this.group.clear();this.view.invalidate();
 }
 draw(effects){
  this.clear();if(!effects?.length)return;
  const v=this.view,w=v.world,vertices=[];
  const point=p=>Array.isArray(p)&&p.length===3&&p.every(Number.isFinite);
  const line=(a,b)=>{if(point(a)&&point(b))vertices.push(...a,...b);};
  const strip=points=>points?.slice(1).forEach((p,i)=>line(points[i],p));
  const mark=(p,r=2)=>{if(point(p))for(let axis=0;axis<3;axis++){const a=[...p],b=[...p];a[axis]-=r;b[axis]+=r;line(a,b);}};
  function box(bounds){
   if(bounds.isEmpty())return;
   const corners=Array.from({length:8},(_,i)=>['x','y','z'].map((k,j)=>bounds[i&(1<<j)?'max':'min'][k]));
   corners.forEach((a,i)=>{for(const bit of [1,2,4])if(!(i&bit))line(a,corners[i|bit]);});
  }
  const triangles=arr=>{for(let i=0;i+2<arr.length;i+=3){line(arr[i],arr[i+1]);line(arr[i+1],arr[i+2]);line(arr[i+2],arr[i]);}};
  function faces(p){
   const entry=p?.key&&v.meshEntry(p.key);if(!entry)return;
   entry.mesh.updateWorldMatrix(true,false);
   if(!p.remove&&!p.hidden){triangles(v.meshWorld(p.key).edgesFor(p));return;}
   const g=entry.original,pos=g.attributes.position,index=g.index,vector=new T.Vector3();
   const face=f=>{const pts=[0,1,2].map(k=>{const i=f*3+k;return vector.fromBufferAttribute(pos,index?index.getX(i):i).applyMatrix4(entry.mesh.matrixWorld).toArray();});triangles(pts);};
   const count=(index?.count??pos.count)/3;
   if(p.faces){for(const f of p.faces)if(f>=0&&f<count)face(f);}else{for(let f=0;f<count;f++)face(f);}
  }
  const drawn=new Set();
  function object(o){
   if(!o||drawn.has('o'+o.id))return;drawn.add('o'+o.id);
   for(const mesh of v.items.children){
    if(mesh.userData.id===o.id){box(new T.Box3().setFromObject(mesh));return;}
    const i=mesh.userData.ids?.indexOf(o.id)??-1;
    if(i>=0){mesh.geometry.computeBoundingBox();const m=new T.Matrix4();mesh.getMatrixAt(i,m);box(mesh.geometry.boundingBox.clone().applyMatrix4(m.premultiply(mesh.matrixWorld)));return;}
   }
   mark(o.p,4*(o.scale??1));
  }
  function road(row,fallback){
   if(!row||drawn.has('r'+row.id))return;drawn.add('r'+row.id);
   const state=w.nodes[row.a]&&w.nodes[row.b]?w:fallback;
   if(state?.nodes[row.a]&&state.nodes[row.b])strip(Array.from({length:25},(_,i)=>roadPosition(state,row,i/24)));
  }
  function city(item){
   if(!item)return;
   const linked=v.linkedWorlds.get(item.id),source=v.linkedSources.get(item.file);
   if(!source){mark(item.p,12);return;}
   const root=linked?.root??new T.Group();
   if(!linked)v.linkedTransform({root},item,source);
   box(source.bounds.clone().applyMatrix4(root.matrixWorld));
  }
  function groundPatch(item){
   if(!item)return;
   const mesh=v.terrainMeshes.find(m=>m.userData.patch===item.id);
   if(mesh){box(new T.Box3().setFromObject(mesh));return;}
   const pts=item.polygon??[[item.x0,item.z0],[item.x1,item.z0],[item.x1,item.z1],[item.x0,item.z1]];
   const matrix=new T.Matrix4();if(item.matrix)matrix.fromArray(item.matrix);
   const ring=pts.map(([x,z],i)=>new T.Vector3(x,item.heights?.[i]??item.height,z).applyMatrix4(matrix).toArray());
   strip([...ring,ring[0]]);
  }
  function groupMember(ref,before){
   const find=(kind,id)=>w[kind].find(i=>i.id===id)??before?.[kind]?.find(i=>i.id===id);
   switch(ref.kind){
   case 'meshPart':faces(ref);break;
   case 'object':object(find('objects',ref.id));break;
   case 'road':road(find('roads',ref.id),before);break;
   case 'worldAssembly':city(find('worldAssemblies',ref.id));break;
   case 'groundPatch':groundPatch(find('groundPatches',ref.id));break;
   case 'junction':mark(w.nodes[ref.id]??before?.nodes[ref.id]);break;
   }
  }
  for(const {kind,key,item,before} of effects){
   switch(kind){
   case 'objects':object(item);break;
   case 'models':for(const o of w.objects)if(o.type===key)object(o);break;
   case 'roads':road(item,before);break;
   case 'nodes':case 'junctions':mark(w.nodes[key]??before?.nodes[key]);for(const r of w.roads)if(r.a===key||r.b===key)road(r,before);break;
   case 'worldAssemblies':city(item);break;
   case 'meshPatches':faces(item);break;
   case 'tunnelRoofs':faces({key:item});break;
   case 'groundPatches':groundPatch(item);break;
   case 'strokes':strip(Array.from({length:33},(_,i)=>[item.x+item.radius*Math.cos(i*Math.PI/16),item.height,item.z+item.radius*Math.sin(i*Math.PI/16)]));break;
   case 'paths':strip(item);break;
   case 'groups':for(const ref of item?.items??[])groupMember(ref,before);break;
   case 'nativeContacts':{const linked=item.placement&&v.linkedWorlds.get(item.placement);triangles(linked?item.points.map(p=>linked.root.localToWorld(new T.Vector3(...p)).toArray()):item.points);break;}
   case 'contacts':triangles(contactTriangles(item));break;
   case 'contactBindings':faces(item.target);break;
   case 'carpEdits':{if(v.native?.edges?.[+key])strip(curvePoints(edgeAt(w,v.native,+key)));break;}
   case 'carpDrafts':{const edge=draftEdge(w,v.native,item);if(edge)strip(curvePoints(edge));break;}
   case 'nativeEdits':case 'routePositions':case 'carpProfiles':case 'routePermissions':mark(v.nativePoint(+key));break;
   case 'carpTraffic':{const ring=v.native?.trafficZones?.[+key]?.ring;if(ring?.length)strip([...ring,ring[0]]);break;}
   case 'textures':{
    for(const r of w.roads)if(Object.values(r.materials??{}).some(m=>m?.texture===key))road(r,before);
    for(const p of w.meshPatches)if(p.surface?.texture===key)faces(p);
    for(const p of w.groundPatches)if(p.material?.texture===key)groundPatch(p);
    if(v.ground&&w.groundMaterial?.texture===key)box(new T.Box3().setFromObject(v.ground));
    break;
   }
   case 'groundMaterial':if(v.ground)box(new T.Box3().setFromObject(v.ground));break;
   }
  }
  if(vertices.length){
   const g=new T.BufferGeometry();g.setAttribute('position',new T.Float32BufferAttribute(vertices,3));
   const lines=new T.LineSegments(g,this.material);lines.renderOrder=1000;this.group.add(lines);v.invalidate();
  }
 }
}
