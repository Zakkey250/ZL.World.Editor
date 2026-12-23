import * as T from 'three';
import {profiles} from './model.js';
import {tunnelSection} from './road-layout.js';

const capacity=64;

export class TerrainCut {
 constructor(){
  this.count={value:0};
  this.axes={value:Array.from({length:capacity},()=>new T.Vector4())};
  this.levels={value:Array.from({length:capacity},()=>new T.Vector4())};
  this.sections=[];this.materials=new WeakSet();
 }
 contains(point){
  for(let i=0;i<this.count.value;i++){
   const axis=this.axes.value[i],level=this.levels.value[i],dx=axis.z-axis.x,dz=axis.w-axis.y;
   const x=point.x-axis.x,z=point.z-axis.y,t=(x*dx+z*dz)/Math.max(.0001,dx*dx+dz*dz);
   if(t<-.005||t>1.005)continue;
   const base=T.MathUtils.lerp(level.x,level.y,t);
   if(point.y>=base-.15&&point.y<=base+level.w&&Math.hypot(x-dx*t,z-dz*t)<level.z)return true;
  }
  return false;
 }
 build(roads,network,focus){
  this.sections=[];
  for(const road of roads){
   const structure=profiles[road.type]?.[3];
   if(structure!=='tunnel'&&structure!=='cut')continue;
   const rows=network.rows.get(road.id);
   if(!rows||rows.length<2)continue;
   const section=structure==='cut'?null:tunnelSection(road.type);
   const ceiling=section?Math.max(...section.map(p=>p[1]))+.64:100;
   const width=section?Math.max(...section.map(p=>Math.abs(p[0]))):1;
   for(let i=0;i<rows.length-1;){
    const first=rows[i];let stop=i+1;
    while(stop+1<rows.length&&rows[stop].d-first.d<9&&first.nx*rows[stop].nx+first.nz*rows[stop].nz>.993)stop++;
    const last=rows[stop];
    this.sections.push({first,last,ceiling,radius:Math.max(first.extent,last.extent)*width+.18});
    i=stop;
   }
  }
  this.focus(focus,true);
 }
 focus(focus,force=false){
  if(!force&&(!this.sections.length||this.last?.distanceToSquared(focus)<35*35))return;
  this.last=focus.clone();
  const distance=({first})=>(first.p[0]-focus.x)**2+(first.p[2]-focus.z)**2;
  const shown=this.sections.toSorted((a,b)=>distance(a)-distance(b)).slice(0,capacity);
  this.count.value=shown.length;
  shown.forEach(({first,last,ceiling,radius},i)=>{
   this.axes.value[i].set(first.p[0],first.p[2],last.p[0],last.p[2]);
   this.levels.value[i].set(first.p[1],last.p[1],radius,ceiling);
  });
 }
 attach(material){
  if(this.materials.has(material))return;
  this.materials.add(material);
  const original=material.onBeforeCompile,programKey=material.customProgramCacheKey();
  material.customProgramCacheKey=()=>programKey+'|ground-openings';
  material.onBeforeCompile=(shader,renderer)=>{
   original.call(material,shader,renderer);
   Object.assign(shader.uniforms,{zlCutCount:this.count,zlCutAxes:this.axes,zlCutLevels:this.levels});
   shader.vertexShader='varying vec3 zlCutPosition;\n'+shader.vertexShader.replace('#include <project_vertex>',
    '#include <project_vertex>\nzlCutPosition=(modelMatrix*vec4(transformed,1.0)).xyz;');
   shader.fragmentShader=`varying vec3 zlCutPosition;\nuniform int zlCutCount;\nuniform vec4 zlCutAxes[${capacity}];\nuniform vec4 zlCutLevels[${capacity}];\n`+
    shader.fragmentShader.replace('#include <alphatest_fragment>',`#include <alphatest_fragment>
     for(int i=0;i<${capacity};i++){
      if(i>=zlCutCount)break;
      vec4 axis=zlCutAxes[i],level=zlCutLevels[i];
      vec2 p=zlCutPosition.xz-axis.xy,delta=axis.zw-axis.xy;
      float length2=max(dot(delta,delta),.0001);
      float t=dot(p,delta)/length2;
      if(t<-.005||t>1.005)continue;
      float floorHeight=mix(level.x,level.y,t);
      if(zlCutPosition.y<floorHeight-.15||zlCutPosition.y>floorHeight+level.w)continue;
      if(distance(p,delta*t)<level.z)discard;
     }`);
  };
  material.needsUpdate=true;
 }
}
