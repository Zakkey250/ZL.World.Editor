import * as T from 'three';

export function assemblyGuides(model,routes,buffer){
 const pivot=model.userData.sourcePivot,paths=[],floors=[],walls=[];
 for(const {control} of routes){
  const curve=new T.CubicBezierCurve3(...control.map(p=>new T.Vector3().fromArray(p.map((v,i)=>v-pivot[i]))));
  const points=curve.getPoints(Math.max(4,Math.min(64,Math.ceil(curve.getLength()/4))));
  for(let i=1;i<points.length;i++)paths.push(...points[i-1].toArray(),...points[i].toArray());
 }
 if(buffer){
  const d=new DataView(buffer);
  if(d.byteLength%32!==0)throw Error('アセンブリの接触判定データが破損しています');
  for(let start=0;start<d.byteLength;start+=32){
   if(d.getUint8(start)!==0)continue;
   const value=offset=>d.getInt16(start+offset,true),flags=d.getUint8(start+3),size=flags&16?4:3;
   const points=Array.from({length:size},(_,i)=>[value(8+i*2)/8-pivot[0],
    value(4)+value(24+i*2)/256-pivot[1],-value(16+i*2)/8-pivot[2]]);
   const out=flags&2?walls:floors;
   for(let i=0;i<size;i++)out.push(...points[i],...points[(i+1)%size]);
  }
 }
 return [[paths,'carp','#f1d379'],[floors,'contacts','#95db80'],[walls,'contacts','#f2ae6b']].filter(([positions])=>positions.length).map(([positions,layer,color])=>{
  const geometry=new T.BufferGeometry();
  geometry.setAttribute('position',new T.Float32BufferAttribute(positions,3));
  const material=new T.LineBasicMaterial({color,depthTest:false,transparent:true,opacity:.72,depthWrite:false});
  const object=new T.LineSegments(geometry,material);
  object.userData={technical:layer,shared:true};object.renderOrder=6;
  return object;
 });
}
