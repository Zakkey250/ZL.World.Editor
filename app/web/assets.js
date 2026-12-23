import * as T from 'three';
import {mergeGeometries} from './vendor/addons/utils/BufferGeometryUtils.js';
import {profiles} from './model.js';
import {tunnelSection} from './road-layout.js';

const cache=new Map();
const material=new T.MeshStandardMaterial({vertexColors:true,roughness:.93});
function builder(){
 const parts=[];
 function part(g,color,x,y,z,sx=1,sy=1,sz=1,rx=0,ry=0,rz=0){
  if(g.index){const plain=g.toNonIndexed();g.dispose();g=plain;}
  g.deleteAttribute('uv');g.scale(sx,sy,sz);g.rotateX(rx);g.rotateY(ry);g.rotateZ(rz);g.translate(x,y,z);
  const c=new T.Color(color), values=new Float32Array(g.attributes.position.count*3);
  for(let i=0;i<values.length;i+=3)c.toArray(values,i);
  g.setAttribute('color',new T.BufferAttribute(values,3));parts.push(g);
 }
 const box=(x,y,z,w,h,d,c,rz=0)=>part(new T.BoxGeometry(),c,x,y,z,w,h,d,0,0,rz);
 const cyl=(x,y,z,rTop,rBottom,h,c,n=12)=>part(new T.CylinderGeometry(rTop,rBottom,h,n,1),c,x,y,z);
 function roof(x,y,z,w,h,d,c){
  const s=new T.Shape();s.moveTo(-w/2,0);s.lineTo(0,h);s.lineTo(w/2,0);s.closePath();
  part(new T.ExtrudeGeometry(s,{depth:d,bevelEnabled:false}),c,x,y,z-d/2);
 }
 function finish(){const g=mergeGeometries(parts);parts.forEach(p=>p.dispose());g.computeBoundingBox();return g;}
 return {box,cyl,part,roof,finish};
}
export function asset(type){
 if(cache.has(type))return cache.get(type);
 const {box,cyl,part,roof,finish}=builder();
 const trim='#d8d7c9',glass='#436369',concrete='#aaa89b',blue='#55717a',coral='#c45e36';
 const slab=(w,d)=>box(0,.08,0,w,.16,d,concrete);
 function windows(z,w,y=2){for(let x=-w/2+1.3;x<w/2-.4;x+=2.25)box(x,y,z,1.35,1.45,.09,glass);}
 if(profiles[type]?.[3]==='fence'){
  if(type==='masonryWall')box(0,1.3,0,7,2.6,.46,'#ab9682');
  else{
   for(const x of [-3.2,0,3.2])box(x,1,0,.16,2,.18,'#526c70');
   for(const y of type==='fence'?[.25,.5,.75,1,1.25,1.5,1.75]:[.5,1,1.5])box(0,y,0,6.45,.065,.08,'#8b9b94');
  }
 } else if(profiles[type]){
  const lanes=profiles[type][0],w=lanes*1.25+1,z=9;
  box(0,.3,0,w,.5,z,type==='gravel'?'#a98e68':'#525d64');
  for(const sign of [-1,1])box(sign*w/2,.36,0,.35,.58,z,'#b9c4c2');
  if(type!=='gravel')for(let i=1;i<lanes;i++)for(let j=-3;j<=3;j+=2)box((i-lanes/2)*1.25,.57,j,.10,.02,1.25,i*2===lanes?'#e7c771':'#e9eeee');
  if(profiles[type][3]==='bridge'){
   box(0,-.12,0,w+.24,type==='slabRoad'?.7:.4,z,'#789097');
   for(const z of [-2.8,2.8])box(0,-.87,z,w*.65,1.8,.6,'#789097');
  }
  if(profiles[type][3]==='tunnel'){
   const outline=tunnelSection(type).map(([x,y])=>[x*(w*.5+.24),.57+y*.56]);
   for(let i=1;i<outline.length;i++){
    const [x,y]=outline[i-1],[u,v]=outline[i];
    box((x+u)/2,(y+v)/2,0,Math.hypot(u-x,v-y)+.12,.21,6,concrete,Math.atan2(v-y,u-x));
   }
  }
 } else if(type==='house'){
  slab(10,9);box(0,2.1,0,8,4,6.8,'#ddd3b8');roof(0,4.15,0,9,2.8,7.8,'#7a5548');
  windows(3.43,8);box(2,1.28,3.48,1.15,2.45,.12,blue);box(2.1,5.7,-1,.8,2,.8,'#ab725b');
 } else if(type==='station'){
  slab(18,13);box(0,1.7,-3.7,14,3.3,4.5,trim);windows(-1.42,14);
  box(0,3.54,-3.7,14.7,.4,5.1,coral);
  for(const x of [-5,5]){box(x,2.05,2.2,.4,4,.4,trim);box(x,.85,2.9,1.1,1.55,.65,coral);box(x,1.34,3.24,.8,.42,.05,glass);}
  box(0,4.24,2.1,16,.5,6,coral);box(0,4.53,2.1,15.85,.12,5.9,'#ededdd');
 } else if(type==='warehouse'){
  slab(21,13);box(0,2.65,0,19,5.2,11,'#929d99');roof(0,5.23,0,20,1.7,12,'#748e91');
  for(let x=-8;x<=8;x+=4){box(x,2,5.55,3.1,3.8,.12,blue);for(let y=.8;y<3.9;y+=.64)box(x,y,5.62,3,.08,.1,'#9bafb0');}
  for(let x=-8;x<10;x+=4)box(x,5.98,0,.17,.15,7.5,'#abc2bd');
 } else if(type==='office'){
  slab(12,9);box(0,3.4,0,11,6.6,8,'#c2b49c');for(const y of [1.75,4.8]){windows(4.04,11,y);windows(-4.04,11,y);}
  box(0,6.8,0,11.5,.4,8.5,trim);box(-2,7.24,-1,3,.7,2,'#818d8d');
 } else if(type==='tower'){
  for(const x of [-2.2,2.2])for(const z of [-2.2,2.2])box(x,4.5,z,.35,9,.35,'#888e85');
  cyl(0,8.6,0,3.8,2,2.2,'#8a9d9b');cyl(0,11.1,0,3.8,3.8,3,'#ccd2bc');cyl(0,13,0,.3,3.95,1,'#a54f38');
 } else if(type==='container'){
  box(0,1.3,0,6.1,2.6,2.45,'#a75d42');for(let x=-2.85;x<3;x+=.4)box(x,1.3,1.24,.12,2.4,.08,'#c78159');
 } else if(type==='lamp'){
  cyl(0,3.6,0,.105,.19,7.2,'#879694',8);box(0,7.1,-.75,.16,.15,1.65,blue);box(0,7,-1.55,.45,.22,.8,trim);
 } else if(type==='cones'){
  for(const x of [-.55,.55]){box(x,.06,0,.65,.12,.65,'#4e5250');cyl(x,.52,0,.05,.3,.85,coral,8);cyl(x,.58,0,.13,.18,.17,trim,8);}
 } else if(type==='barrier'){
  box(0,.6,0,4,1.2,.62,concrete);for(let x=-1.5;x<2;x+=1)box(x,.8,.32,.42,.42,.06,coral,-.2);
 } else if(['pine','oak','shrub'].includes(type)){
  if(type==='pine'){
   cyl(0,1.8,0,.2,.32,3.6,'#5e5941',7);
   for(const [y,r,h,col] of [[3.4,2.2,4.8,'#274f41'],[5.2,1.85,4.2,'#376047'],[6.6,1.3,3.4,'#446b4c']])cyl(0,y,0,.05,r,h,col,9);
  }else{
   const s=type==='oak'?1:.36;cyl(0,2*s,0,.23*s,.38*s,4*s,'#62513d',7);
   for(const [x,y,z,r,c] of [[0,5.7,0,2.8,'#6c8347'],[-1.6,4.4,.4,1.9,'#536e40'],[1.4,4.9,1,2.1,'#87924e'],[.5,4.6,-1.5,2,'#708846']])
    part(new T.IcosahedronGeometry(1,1),c,x*s,y*s,z*s,r*s,r*s,r*s);
  }
 }else if(type==='water'){box(0,0,0,24,.08,24,'#4b9396');}
 else if(type==='cross'||type==='tee'){
  box(0,.3,0,3,.5,8,'#59636a');box(type==='tee'?1.3:0,.31,0,type==='tee'?5.5:8,.5,3,'#59636a');
  for(const x of [-.8,0,.8])box(x,.58,2.2,.4,.02,.6,trim);
 }else if(type==='point'){for(const x of [-2,2])cyl(x,.35,0,.8,.8,.6,'#60d0bf');box(0,.26,0,4,.3,.3,'#bce9d7');}
 else {const colors={raise:'#829754',cut:'#aa7752',level:'#aba177',grass:'#849c59',earth:'#ab895e',rock:'#929998'};box(0,.35,0,6,.7,6,'#84664c');box(0,.8,0,6,.3,6,colors[type]??concrete);
  if(type==='raise'||type==='rock')part(new T.IcosahedronGeometry(1,0),colors[type],0,1,0,2.6,1.8,2.5);}
 const geom=finish();cache.set(type,geom);return geom;
}
export function assetMesh(type){return new T.Mesh(asset(type),material);}
export {material as assetMaterial};
