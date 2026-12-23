import * as T from 'three';

export function horizontalDistance(bounds,x,z){
 const dx=Math.max(bounds[0]-x,0,x-bounds[3]),dz=Math.max(bounds[2]-z,0,z-bounds[5]);
 return dx*dx+dz*dz;
}

export function installedBackdrop(id,{hash,ordinal,owner},name){
 if(/sky|panorama|(?:^|_)pan_|horizon/i.test(name))return true;
 if(owner===0xfffffffb)return true;
 if(id===28069&&[0xecf98a90,0xe7c4c3e4,0xff561f93,0xb9a162c6].includes(hash))return true;
 return id===3424&&[0x1e11b4f0,0x1e11c12b].includes(hash)||
  id===1907&&hash===0xecf98a90&&ordinal>=1551&&ordinal<=1567||
  id===1851&&hash===0xff561f93||id===28068&&hash===0x948d1af7;
}

export function tunnelCeiling(section,draw,name,positions,indices,zones){
 if(/(?:tun(?:nel)?[_-]?(?:roof|ceil)|(?:roof|ceil)[_-]?tun(?:nel)?)/i.test(name))return true;
 // The downtown tunnel uses the same cast concrete texture as other architecture.
 // Its ceiling faces point down, while shoulders and retaining walls use the same material.
 const [x0,y0,z0,x1,y1,z1]=draw.bounds,x=(x0+x1)/2,z=(z0+z1)/2;
 const covered=()=>zones.some(zone=>{
  const [l,f,r,b]=zone.bounds;
  return x>=l&&x<=r&&z>=f&&z<=b&&(!zone.height||y0<=zone.height+20&&y1>=zone.height-32)&&contains(zone.ring,x,z);
 });
 if(!(/(?:tun(?:nel)?|tunnl)/i.test(name)||
  draw.hash===0x1f65432f&&[3607,3608,3609].includes(section)||
  /concrete|cement|castbare|pavb/i.test(name)&&covered()))return false;
 let area=0,down=0;
 for(let i=draw.first;i<draw.first+draw.size;i+=3){
  const a=indices[i]*3,b=indices[i+1]*3,c=indices[i+2]*3;
  const ux=positions[b]-positions[a],uy=positions[b+1]-positions[a+1],uz=positions[b+2]-positions[a+2];
  const vx=positions[c]-positions[a],vy=positions[c+1]-positions[a+1],vz=positions[c+2]-positions[a+2];
  const y=uz*vx-ux*vz,length=Math.hypot(uy*vz-uz*vy,y,ux*vy-uy*vx);
  area+=length;if(y<-.62*length)down-=y;
 }
 return down>2&&down>=area*.60;
}
function contains(ring,x,z){
 let inside=false;
 for(let i=0,j=ring.length-1;i<ring.length;j=i++){
  const [a,b]=ring[i],[c,d]=ring[j];
  if((b>z)!==(d>z)&&x<a+(z-b)*(c-a)/(d-b))inside=!inside;
 }
 return inside;
}
function distanceToEdge(ring,x,z,best){
 for(let i=0;i<ring.length;i++){
  const [a,b]=ring[i],[c,d]=ring[(i+1)%ring.length],dx=c-a,dz=d-b;
  const t=T.MathUtils.clamp(((x-a)*dx+(z-b)*dz)/(dx*dx+dz*dz||1),0,1);
  best=Math.min(best,(x-a-t*dx)**2+(z-b-t*dz)**2);
 }
 return best;
}

export class InstalledVisibility {
 constructor(data,sections){
  this.sections=sections;this.forward=data.forward;this.overlaps=data.overlaps;
  this.boxes=new Map();
  for(const section of sections.values())if(section.bounds)
   this.boxes.set(section.id,new T.Box3(new T.Vector3(...section.bounds.slice(0,3)),new T.Vector3(...section.bounds.slice(3))));
  this.panoramas=new Map(data.panoramas.map(p=>[p.id,p]));
  this.hillside=data.rockportHillside;this.coast=data.coast;
  this.materials=data.materials;
  this.bridge=data.bridge;
  this.connector=new Set(this.bridge?.sections??[]);
  this.zones=data.zones.map(zone=>{
   const xs=zone.outline.map(p=>p[0]),zs=zone.outline.map(p=>p[1]);
   return {...zone,sections:new Set(zone.sections),bounds:[Math.min(...xs),0,Math.min(...zs),Math.max(...xs),0,Math.max(...zs)]};
  });
  this.city=this.zones.filter(z=>z.city&&sections.has(z.id)&&z.sections.has(z.id));
  this.base=this.zones.filter(z=>!z.city);
 }
 update(eye,frustum,focus){
  const {x,z}=eye;
  this.x=x;this.z=z;this.frustum=frustum;
  const inZone=zone=>horizontalDistance(zone.bounds,x,z)===0&&contains(zone.outline,x,z);
  let best=this.base.find(inZone);
  let min=this.sections.get(best?.id)?.bounds?horizontalDistance(this.sections.get(best.id).bounds,x,z):Infinity;
  for(const zone of this.city){
   if(!inZone(zone))continue;
   const dist=horizontalDistance(this.sections.get(zone.id).bounds,x,z);
   if(!best||dist<min||dist===min&&!best.city){best=zone;min=dist;}
  }
  if(!best){
   let nearest=Infinity;
   for(const zone of this.zones){
    if(horizontalDistance(zone.bounds,x,z)>nearest)continue;
    const d=distanceToEdge(zone.outline,x,z,nearest);
    if(d<nearest){best=zone;nearest=d;}
   }
  }
  this.zone=best;
  const bridge=this.bridge?.bounds;
  this.bridgeActive=Boolean(bridge&&x>=bridge[0]&&x<=bridge[2]&&z>=bridge[1]&&z<=bridge[3]);
  // An editor orbit can put the eye outside the player's driving sector.
  // Only add nearby detailed sections at the look target. Scenic shells
  // retain the camera's own source visibility and cannot enter via the focus.
  this.focus=focus&&horizontalDistance([focus.x,0,focus.z,focus.x,0,focus.z],x,z)>110**2&&
   Math.abs(eye.y-focus.y)>100?focus:null;
  this.focusZone=this.focus&&this.zones.find(zone=>horizontalDistance(zone.bounds,focus.x,focus.z)===0&&
   contains(zone.outline,focus.x,focus.z));
  this.eligible=new Set();this.owners=new Map();
  for(const section of this.sections.values())if(this.visibleSection(section))this.eligible.add(section.id);
  this.candidates=new Set(this.eligible);
  if(this.bridgeActive)for(const id of this.connector)this.candidates.add(id);
 }
 visibleSection(section){
  const {id,bounds,region,native}=section,x=this.x,z=this.z;
  if(id===26000)return false;
  if(native||!bounds)return false;
  const distance=horizontalDistance(bounds,x,z),source=this.zone?.sections.has(id)??true;
  const panorama=this.panoramas.get(id);
  if(this.bridgeActive&&this.connector.has(id)&&!this.bridge.tagged)return true;
  if(this.bridge?.tagged&&[1857,37189,37226].includes(id)&&x>1850&&x<2800&&z>850&&z<3050&&
    distance<1200**2&&this.frustum.intersectsBox(this.boxes.get(id)))return true;
  if(region==='ZL.World.Loader'||region==='WorldUnited')return distance<=650**2;
  if(!source)return Boolean(!panorama&&this.focusZone?.sections.has(id)&&
   horizontalDistance(bounds,this.focus.x,this.focus.z)<=650**2&&this.frustum.intersectsBox(this.boxes.get(id)));
  if(distance<=650**2)return true;
  if(panorama&&!panorama.exclusive)return false;
  if(!panorama?.exclusive&&distance>this.forward**2)return false;
  return this.frustum.intersectsBox(this.boxes.get(id));
 }
 drawVisible(id,{hash,ordinal,owner,bounds}){
  if(owner===0xffffffff||hash===0xD2E09151||hash===0x29D9478C)return false;
  if(this.overlaps[owner]){
   if(!this.owners.has(owner))this.owners.set(owner,this.overlaps[owner].find(p=>this.eligible.has(p)));
   const primary=this.owners.get(owner);
   if(primary!==undefined&&primary!==id)return false;
  }
  const x=this.x,z=this.z,distance=horizontalDistance(bounds,x,z);
  const near=owner===0xfffffffd,far=owner===0xfffffffc,farOnly=owner===0xfffffffb;
  const taggedBridge=this.bridge?.tagged&&this.connector.has(id);
  const bridgeDraw=taggedBridge&&(near||far||owner===0xfffffffa);
  if(bridgeDraw){
   if(!this.bridgeActive||distance>this.forward**2)return false;
   if(near&&distance>=1000**2||far&&hash!==0x729b16f5&&distance<850**2)return false;
  }else{
   if(!this.eligible.has(id)&&!(taggedBridge&&this.bridgeActive&&farOnly))return false;
   if(near&&distance>=240**2||(far||farOnly)&&distance<240**2)return false;
  }
  if(this.panoramas.get(id)?.canyon&&this.coast&&hash!==0x89aa62ac&&!near&&!far&&distance>650**2)return false;
  if(!this.panoramas.has(id)&&distance>this.forward**2)return false;
  if(!this.hillside)return true;
  const palmont=this.zone?.id>=1000&&this.zone?.id<2000;
  if(palmont&&(id===1851&&hash===0xff561f93||id===28068&&hash===0x948d1af7))return false;
  if(id===3424&&(hash===0x1e11b4f0||hash===0x1e11c12b)||
    id===1907&&hash===0xecf98a90&&ordinal>=1551&&ordinal<=1567)return distance>=650**2;
  if(id!==28069||![0xecf98a90,0xe7c4c3e4,0xff561f93,0xb9a162c6].includes(hash))return true;
  return !palmont&&distance>=650**2&&Math.hypot(x+520,z+2509)>275&&Math.hypot(x+24,z+3669)>275;
 }

 distanceLimits(id,{hash,ordinal,owner}){
  const near=owner===0xfffffffd,far=owner===0xfffffffc,farOnly=owner===0xfffffffb;
  const bridge=this.bridge?.tagged&&this.connector.has(id)&&(near||far||owner===0xfffffffa);
  const panorama=this.panoramas.get(id);
  let min=far||farOnly?240:0,max=panorama?null:this.forward;
  if(near)max=Math.min(max??Infinity,240);
  if(bridge){min=far&&hash!==0x729b16f5?850:0;max=near?Math.min(this.forward,1000):this.forward;}
  if(panorama?.canyon&&this.coast&&hash!==0x89aa62ac&&!near&&!far)max=Math.min(max??Infinity,650);
  if(this.hillside&&(id===3424&&[0x1e11b4f0,0x1e11c12b].includes(hash)||
     id===1907&&hash===0xecf98a90&&ordinal>=1551&&ordinal<=1567||
     id===28069&&[0xecf98a90,0xe7c4c3e4,0xff561f93,0xb9a162c6].includes(hash)))min=Math.max(min,650);
  return {min,max};
 }
}

// Range is measured from the closest point of the draw bounds.
export function rangeBoundary(bounds,metres){
 const [x0,y,z0,x1,,z1]=bounds;
 const corners=[[x1,z1],[x0,z1],[x0,z0],[x1,z0]];
 const points=corners.flatMap(([x,z],corner)=>Array.from({length:17},(_,i)=>{
  const a=(corner+i/16)*Math.PI/2;
  return [x+metres*Math.cos(a),y+.35,z+metres*Math.sin(a)];
 }));
 return [...points,points[0]];
}
