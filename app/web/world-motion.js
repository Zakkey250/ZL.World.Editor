import * as T from 'three';

const basis=new T.Matrix4().makeRotationX(-Math.PI/2),inverse=basis.clone().invert();
const nativeMatrix=values=>new T.Matrix4().fromArray(values);
const tempA=new T.Quaternion(),tempB=new T.Quaternion();
const rotation=new T.Matrix4(),axisMatrix=new T.Matrix4();
const axes=[new T.Vector3(1,0,0),new T.Vector3(0,1,0),new T.Vector3(0,0,1)];
const radians=Math.PI/180;
const padding=new T.Vector3(100,100,100);
function packedPose(motion,seconds,target){
 const {frames,flags,rate,matrix,rotation:speed,amplitude}=motion;
 const count=frames.length/16;
 if(count){
  const span=Math.min(count,(flags&0x3fffffff)||count);
  const clock=seconds*15*rate;
  let frame=flags&0x80000000?clock%span:Math.min(clock,span-1);
  if(flags&0x40000000){
   const ping=clock%(2*span);frame=ping<span?ping:Math.max(0,2*span-ping-1);
  }
  const a=Math.floor(frame),b=Math.min(a+1,count-1),alpha=frame-a;
  for(let i=0;i<16;i++)target.elements[i]=frames[a*16+i]*(1-alpha)+frames[b*16+i]*alpha;
  return Boolean((flags&0xc0000000)||clock<span-1)&&span>1;
 }
 target.copy(matrix);
 rotation.identity();
 for(let i=0;i<3;i++){
  if(!speed[i])continue;
  const wave=speed[i]>0?Math.round(2*Math.abs(amplitude)/(speed[i]*(4/30))):0;
  let angle=(seconds*speed[i]*rate/2)%360;
  if(wave>0){
   const duration=wave/(15*rate)+10/60;
   const cycle=Math.floor(seconds/duration),t=seconds%duration,midpoint=wave/(30*rate);
   const phase=t<midpoint?t:Math.max(midpoint,t-10/60);
   angle=Math.sin(Math.PI*phase*15*rate/wave)*Math.abs(amplitude)*(cycle%2?-1:1);
  }
  rotation.premultiply(axisMatrix.makeRotationAxis(axes[i],angle*radians));
 }
 target.multiply(rotation);
 return speed.some(Boolean);
}
function readPair(track,time){
 const length=track.values.length/track.width;
 const frame=Math.min(Math.max(0,time*track.fps),length-1),i=Math.floor(frame);
 return [i*track.width,Math.min(i+1,length-1)*track.width,frame-i];
}
function sample(track,time,v){
 const [a,b,t]=readPair(track,time),d=track.values;
 v.set(d[a]+(d[b]-d[a])*t,d[a+1]+(d[b+1]-d[a+1])*t,d[a+2]+(d[b+2]-d[a+2])*t);
}
function pose(part,time){
 const matrix=part.rest.clone();
 if(!part.translation&&!part.rotation&&!part.scale)return matrix;
 const p=new T.Vector3(),q=new T.Quaternion(),s=new T.Vector3();
 matrix.decompose(p,q,s);
 if(part.translation)sample(part.translation,time,p);
 if(part.scale)sample(part.scale,time,s);
 if(part.rotation){
  const [a,b,t]=readPair(part.rotation,time),d=part.rotation.values;
  tempA.fromArray(d,a);tempB.fromArray(d,b);q.copy(tempA).slerp(tempB,t).normalize();
 }
 return matrix.compose(p,q,s);
}
function inside(ring,x,z){
 let result=false;
 for(let i=0,j=ring.length-1;i<ring.length;j=i++){
  const [a,b]=ring[i],[c,d]=ring[j];
  if((b>z)!==(d>z)&&x<a+(z-b)*(c-a)/(d-b))result=!result;
 }
 return result;
}
export class WorldMotion {
 constructor(owner,loadAsset,disposeAsset){
  this.owner=owner;this.loadAsset=loadAsset;this.disposeAsset=disposeAsset;this.root=new T.Group();
  this.root.visible=false;owner.view.scene.add(this.root);this.cache=new Map();this.clear();
 }
 clear(){
  this.root.clear();
  for(const asset of this.cache.values())asset.then(model=>{if(model)this.disposeAsset(model);});
  this.cache.clear();this.instances=[];this.packed=[];this.zones=[];this.scrolls={};this.sequences={};this.waterSurfaces=new Set();this.ready=false;this.generation=null;this.lastZone=null;
 }
 async prepare(session){
  if(this.generation===session.token)return;
  const key=session.token;this.generation=key;
  try{
   const data=await this.owner.host('mwMotion',key);
   if(this.generation!==key)return;
   if(!data){this.generation=null;return;}
   this.scrolls=data.scrolls??{};this.sequences=data.sequences??{};
   this.waterSurfaces=new Set(data.waterSurfaces??[]);
   this.zones=(data.zones??[]).filter(zone=>zone.outline.length>=3).map(zone=>{
    const x=zone.outline.map(p=>p[0]),z=zone.outline.map(p=>p[1]);
    const minX=Math.min(...x),maxX=Math.max(...x),minZ=Math.min(...z),maxZ=Math.max(...z);
    return {...zone,minX,maxX,minZ,maxZ,area:(maxX-minX)*(maxZ-minZ)};
   }).sort((a,b)=>a.area-b.area);
   const trees=(data.trees??[]).map(parts=>parts.map(part=>({...part,rest:nativeMatrix(part.matrix)})));
   this.instances=(data.instances??[]).filter(i=>trees[i.tree]?.length).map(i=>{
    const parts=trees[i.tree],length=Math.max(0,...parts.flatMap(part=>
     [part.translation,part.rotation,part.scale].filter(Boolean).map(a=>(a.values.length/a.width-1)/a.fps)));
    const anchor=new T.Vector3().fromArray(i.matrix,12).applyMatrix4(basis);
    return {...i,parts,length,placement:nativeMatrix(i.matrix),anchor,bounds:new T.Box3(anchor.clone().sub(padding),anchor.clone().add(padding))};
   });
   this.packed=(data.packed??[]).map(m=>{
    const anchor=new T.Vector3().fromArray(m.frames.length?m.frames:m.matrix,12).applyMatrix4(basis);
    const bounds=new T.Box3(anchor.clone(),anchor.clone()),p=new T.Vector3();
    for(let at=12;at<m.frames.length;at+=16)bounds.expandByPoint(p.fromArray(m.frames,at).applyMatrix4(basis));
    return {...m,matrix:nativeMatrix(m.matrix),anchor,bounds:bounds.expandByVector(padding)};
   });
   this.ready=true;this.owner.schedule();this.owner.view.invalidate();
  }catch(err){if(this.generation===key)this.generation=null;console.warn('World animation',err.message);}
 }
 visibleSections(focus){
  const {x,z}=focus;
  const zone=this.zones.find(zon=>x>=zon.minX&&x<=zon.maxX&&z>=zon.minZ&&z<=zon.maxZ&&inside(zon.outline,x,z));
  if(zone)this.lastZone=zone;
  else if(this.lastZone&&Math.hypot(x-(this.lastZone.minX+this.lastZone.maxX)/2,z-(this.lastZone.minZ+this.lastZone.maxZ)/2)>850)this.lastZone=null;
  return this.lastZone?.sections??null;
 }
 attachModel(obj,model){
  const token=this.generation;
  if(!this.cache.has(model))this.cache.set(model,
   this.loadAsset(this.owner.host,token,model,false,'mwAnimated',true).catch(error=>{
    console.warn('World animation model',model,error.message);return null;
   }));
  this.cache.get(model).then(mesh=>{
   if(mesh&&this.generation===token){obj.add(mesh.clone(true));this.owner.view.invalidate();}
  });
 }
 updateVisible(focus,reach,frustum,sections){
  const canDraw=instance=>(!sections||instance.section===26000||sections.has(instance.section))&&
   Math.hypot(instance.anchor.x-focus.x,instance.anchor.z-focus.z)<reach&&frustum.intersectsBox(instance.bounds);
  for(const instance of this.instances){
   const show=canDraw(instance);
   if(instance.root){instance.root.visible=show;continue;}
   if(!show)continue;
   const root=new T.Group();root.matrixAutoUpdate=false;instance.root=root;
   instance.objects=instance.parts.map(part=>{
    const obj=new T.Group();obj.matrixAutoUpdate=false;root.add(obj);
    if(part.model)this.attachModel(obj,part.model);
    return obj;
   });
   this.root.add(root);
  }
  for(const motion of this.packed){
   const visible=canDraw(motion);
   if(motion.root){motion.root.visible=visible;continue;}
   if(!visible)continue;
   const root=new T.Group();root.matrixAutoUpdate=false;motion.root=root;
   this.root.add(root);this.attachModel(root,motion.model);
  }
 }
 tick(seconds){
  if(!this.root.visible)return false;
  let running=false;
  const matrix=new T.Matrix4();
  for(const motion of this.packed){
   if(!motion.root?.visible)continue;
   const playing=packedPose(motion,seconds,matrix);
   motion.root.matrix.copy(basis).multiply(matrix).multiply(inverse);
   motion.root.matrixWorldNeedsUpdate=true;
   running=running||playing;
  }
  for(const instance of this.instances){
   if(!instance.root?.visible)continue;
   const span=instance.length+instance.delay,t=span>0?Math.min((seconds*instance.speed)%span,instance.length):0;
   const cumulative=[];
   for(const [i,part] of instance.parts.entries()){
    const parent=part.parent<0?instance.placement:cumulative[part.parent];
    const m=parent.clone().multiply(pose(part,t));cumulative.push(m);
    instance.objects[i].matrix.copy(basis).multiply(m).multiply(inverse);
    instance.objects[i].matrixWorldNeedsUpdate=true;
   }
   running||=instance.length>0;
  }
  return running;
 }
}
