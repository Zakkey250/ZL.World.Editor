import * as T from 'three';

export function* installedBarrierBatches(buffer){
 const view=new DataView(buffer),u=i=>view.getUint32(i,true),f=i=>view.getFloat32(i,true);
 const check=ok=>{if(!ok)throw Error('W2C の既設バリアウォールデータが無効です');};
 check(buffer.byteLength>=8&&u(0)===0x31424d57);
 const count=u(4),batches=new Map();let at=8;
 check(count>0&&count<=50000);
 for(let row=0;row<count;row++){
  check(at+52<=buffer.byteLength);
  const meshes=u(at+16),vertices=u(at+20),indices=u(at+24);
  const x=f(at+28),z=-f(at+32),meshAt=at+52,vertexAt=meshAt+44*meshes,idxAt=vertexAt+24*vertices;
  at=idxAt+4*indices;
  check(meshes<=16&&vertices<=1024&&indices<=4096&&at<=buffer.byteLength);
  for(let i=0;i<meshes;i++){
   const m=meshAt+i*44,hash=u(m),v=u(m+4),n=u(m+8),first=u(m+12),size=u(m+16);
   check(v+n<=vertices&&first+size<=indices&&size%3===0);
   const key=hash+':'+Math.floor(x/420)+':'+Math.floor(z/420);
   if(!batches.has(key))batches.set(key,{hash,positions:[],uv:[],indices:[]});
   const batch=batches.get(key),start=batch.positions.length/3;
   for(let j=0;j<n;j++){
    const p=vertexAt+(v+j)*24;
    batch.positions.push(f(p),f(p+8),-f(p+4));batch.uv.push(f(p+16),f(p+20));
   }
   for(let j=0;j<size;j++){
    const index=u(idxAt+4*(first+j));check(index<n);batch.indices.push(start+index);
   }
  }
 }
 check(at===buffer.byteLength);
 for(const {hash,positions,uv,indices} of batches.values()){
  const geometry=new T.BufferGeometry();
  geometry.setAttribute('position',new T.Float32BufferAttribute(positions,3));
  geometry.setAttribute('uv',new T.Float32BufferAttribute(uv,2));
  geometry.setIndex(indices);geometry.computeBoundingSphere();geometry.computeBoundingBox();
  yield {hash,geometry};
 }
}
