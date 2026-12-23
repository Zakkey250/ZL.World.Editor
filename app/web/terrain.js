import * as T from 'three';

export function patchOutline(patch){
 return patch.polygon??[[patch.x0,patch.z0],[patch.x1,patch.z0],[patch.x1,patch.z1],[patch.x0,patch.z1]];
}
export function polygonTriangles(points){
 return T.ShapeUtils.triangulateShape(points.map(p=>new T.Vector2(...p)),[]);
}
const turn=(a,b,c)=>(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
const same=(a,b)=>Math.hypot(a[0]-b[0],a[1]-b[1])<.01;
export function terrainPolygon(points,heights=null){
 const polygon=[];
 for(const p of points){
  const q=[p[0],p[2]];
  if(!polygon.length||!same(q,polygon.at(-1))){polygon.push(q);heights?.push(p[1]);}
 }
 if(polygon.length>1&&same(polygon[0],polygon.at(-1))){polygon.pop();heights?.pop();}
 if(polygon.length<3||polygon.length>1500)throw Error('輪郭を 3〜1,500 点で指定してください');
 const n=polygon.length,box=new T.Box2().setFromPoints(polygon.map(p=>new T.Vector2(...p))),size=box.getSize(new T.Vector2());
 if(Math.min(size.x,size.y)<2||Math.max(size.x,size.y)>4000)throw Error('地面の幅と奥行きを 2〜4,000 m で指定してください');
 const within=(a,b,c)=>c.every((v,k)=>v>=Math.min(a[k],b[k])-.0001&&v<=Math.max(a[k],b[k])+.0001);
 for(let i=0;i<n;i++)for(let j=i+2;j<n;j++){
  if(i===0&&j===n-1)continue;
  const a=polygon[i],b=polygon[(i+1)%n],c=polygon[j],d=polygon[(j+1)%n];
  const x=turn(a,b,c),y=turn(a,b,d),u=turn(c,d,a),v=turn(c,d,b);
  if(x*y<0&&u*v<0||Math.abs(x)<1e-6&&within(a,b,c)||Math.abs(y)<1e-6&&within(a,b,d)||
   Math.abs(u)<1e-6&&within(c,d,a)||Math.abs(v)<1e-6&&within(c,d,b))throw Error('輪郭が交差しています');
 }
 if(!polygonTriangles(polygon).length)throw Error('面積のある輪郭を指定してください');
 return polygon;
}
export function patchMesh(patch){
 const positions=patchOutline(patch).map(([x,z],i)=>[x,patch.heights?.[i]??patch.height,z]);
 let faces=patch.faces??polygonTriangles(patchOutline(patch));
 const maxEdge=Math.max(...faces.flatMap(f=>f.map((a,k)=>{
  const b=f[(k+1)%3];return Math.hypot(positions[a][0]-positions[b][0],positions[a][2]-positions[b][2]);
 })));
 let step=maxEdge;
 while(step>2.5&&faces.length*4<=24000){
  const midpoints=new Map(),middle=(a,b)=>{
   const id=Math.min(a,b)+'/'+Math.max(a,b);
   if(!midpoints.has(id)){
    midpoints.set(id,positions.length);positions.push(positions[a].map((v,k)=>(v+positions[b][k])/2));
   }
   return midpoints.get(id);
  };
  faces=faces.flatMap(([a,b,c])=>{
   const x=middle(a,b),y=middle(b,c),z=middle(c,a);
   return [[a,x,z],[x,b,y],[z,y,c],[x,y,z]];
  });
  step/=2;
 }
 const g=new T.BufferGeometry();
 g.setAttribute('position',new T.Float32BufferAttribute(positions.flat(),3));
 g.setAttribute('uv',new T.Float32BufferAttribute(new Float32Array(positions.length*2),2));
 g.setIndex(faces.flatMap(([a,b,c])=>turn([positions[a][0],positions[a][2]],[positions[b][0],positions[b][2]],[positions[c][0],positions[c][2]])>0?[a,c,b]:[a,b,c]));
 return g;
}
