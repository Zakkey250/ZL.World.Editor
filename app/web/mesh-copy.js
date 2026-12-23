import * as T from 'three';

// Face IDs in a selection refer to the original mesh. Cuts and visibility
// masks can produce several rendered triangles for one original face.
export function copyFaceGeometry(entry,faces){
 const mesh=entry.mesh,geometry=mesh.geometry,index=geometry.index;
 mesh.updateWorldMatrix(true,false);
 const chosen=faces&&new Set(faces),origins=entry.previewFaceMap??entry.faceMap;
 const mirrored=mesh.matrixWorld.determinant()<0,parts=[];
 const count=index?.count??geometry.attributes.position.count;
 const groups=Array.isArray(mesh.material)?geometry.groups:[{start:0,count,materialIndex:0}];
 for(const group of groups){
  const used=new Map(),vertices=[],indices=[];
  const end=Math.min(count,group.start+group.count,geometry.drawRange.start+geometry.drawRange.count);
  for(let i=Math.max(group.start,geometry.drawRange.start);i+2<end;i+=3){
   if(chosen&&!chosen.has(origins?.[i/3]??i/3))continue;
   for(const k of mirrored?[0,2,1]:[0,1,2]){
    const at=index?index.getX(i+k):i+k;
    if(!used.has(at)){used.set(at,vertices.length);vertices.push(at);}
    indices.push(used.get(at));
   }
  }
  if(!indices.length)continue;
  const copy=new T.BufferGeometry();
  for(const [name,a] of Object.entries(geometry.attributes)){
   const values=new Float32Array(vertices.length*a.itemSize);
   for(let i=0;i<vertices.length;i++)for(let k=0;k<a.itemSize;k++)
    values[i*a.itemSize+k]=a.getComponent(vertices[i],k);
   copy.setAttribute(name,new T.BufferAttribute(values,a.itemSize));
  }
  copy.setIndex(indices);copy.applyMatrix4(mesh.matrixWorld);
  parts.push(new T.Mesh(copy,Array.isArray(mesh.material)?mesh.material[group.materialIndex]:mesh.material));
 }
 return parts;
}
