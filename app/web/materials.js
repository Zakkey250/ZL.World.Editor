import * as T from 'three';
import {roadCenterLine,roadTexturePeriod} from './model.js';

export const surfaces=[
 ['road','路面'],['centerLane','中央寄りの車線'],['centerLine','センターライン'],['ground','地面'],
 ['wall','壁'],['wallL','左壁'],['wallR','右壁'],['bridge','橋梁'],['tunnel','トンネル'],
 ['zebra','センターゼブラ'],['median','中央分離帯'],['walkL','左歩道'],['walkR','右歩道'],['sideL','左側道'],['sideR','右側道'],
 ['bridgePillar','橋脚']
];

export function roadMaterialSlots(road,structure){
 if(structure==='fence')return road.type==='masonryWall'?['wall']:[];
 const slots=['road','centerLane','centerLine','zebra','median','walkL','walkR','wallL','wallR','sideL','sideR'];
 if(structure==='bridge')slots.push('bridge','bridgePillar');
 if(structure==='tunnel')slots.push('tunnel','wall');
 return slots;
}

export const swatches=[
 ['asphalt','アスファルト','#5b6067','#858989'],['concrete','コンクリート','#adb0a6','#717d7b'],
 ['brick','レンガ','#946954','#cab3a1'],['pavers','舗装ブロック','#8c9191','#6c7577'],
 ['gravel','砂利','#9c886d','#ccbc97'],['grass','草地','#79895b','#9ca771'],
 ['soil','土','#8c755d','#a28a71'],['stone','石材','#7e8486','#c6c2b5'],
 ['metal','金属','#657b80','#a8bac0'],['tile','タイル','#98a9a5','#788883'],['zebra','黄色の斜線','#42454a','#edba49'],
 ['yellowPaint','黄色の塗装','#dfba64','#ddae54'],['whitePaint','白色の塗装','#e6e3d7','#d7d8d4']
];

const defaults={road:'asphalt',ground:'grass',wall:'concrete',bridge:'concrete',tunnel:'tile',
 walkL:'pavers',walkR:'pavers',sideL:'asphalt',sideR:'asphalt',zebra:'zebra',median:'concrete',centerLine:'yellowPaint'};
const maps=new Map(), materials=new Map();
const sampledRoadTextures=new WeakMap(),pendingRoadTextures=new WeakMap();
// Verified World/United road textures and the lane defaults named by FRS LanePaints.
const lanePairs=new Map([[0x28CD68E6,0x961C1AEF],[0x7AA659FF,0xD1C901EF]]);
const centerPaints=new Set(lanePairs.values());
const shoulderPaints=new Set([0xBCD16BB4]);
let invalidate=()=>{};

export function setTextureRedraw(callback){invalidate=callback;}
export function textureData(world,id){return world.textures?.[id]??sampledRoadTextures.get(world)?.get(id);}
function nativePaintHash(world,id){
 const asset=textureData(world,id);
 if(!asset?.native)return null;
 return asset.hash??Number.parseInt(/^NFS ([0-9a-f]{8})$/i.exec(asset.name)?.[1],16);
}
const companionKey=hash=>'nfs-road-companion-'+hash;
function companionTexture(world,hash){
 const key=companionKey(hash);
 return (textureData(world,key)?key:null)??Object.keys(world.textures??{}).find(id=>nativePaintHash(world,id)===hash);
}
export function loadRoadPaintCompanions(world,game,onLoaded){
 const session=game.session;
 if(!session)return;
 let pending=pendingRoadTextures.get(world);
 if(pending?.session!==session){pending={session,hashes:new Set()};pendingRoadTextures.set(world,pending);}
 for(const road of world.roads){
  if(road.materials?.centerLane)continue;
  const hash=lanePairs.get(nativePaintHash(world,road.materials?.road?.texture));
  if(!hash||pending.hashes.has(hash)||companionTexture(world,hash))continue;
  pending.hashes.add(hash);
  game.sampleGameTexture(hash).then(sample=>{
   if(!sample||session!==game.session||pending!==pendingRoadTextures.get(world))return;
   if(!sampledRoadTextures.has(world))sampledRoadTextures.set(world,new Map());
   sampledRoadTextures.get(world).set(companionKey(hash),sample);
   onLoaded();
  }).catch(()=>{pending.hashes.delete(hash);});
 }
}
export function nativeRoadPaint(world,id){
 const hash=nativePaintHash(world,id);
 return lanePairs.has(hash)?'divider':centerPaints.has(hash)?'center':shoulderPaints.has(hash)?'shoulder':null;
}
export function lanePaintOptions(world,road){
 const lane=finishFor(world,road,'road'),center=finishFor(world,road,'centerLane');
 const lanePaint=nativeRoadPaint(world,lane.texture),centerPaint=nativeRoadPaint(world,center.texture);
 const separate=road.centerLineEnabled!=null||Boolean(road.materials?.centerLine)||road.centerLine==='none';
 const marking=separate?roadCenterLine(road):centerPaint==='center'?'none':
  lanePaint==='divider'&&!road.materials?.centerLane?(road.centerLine??'solid'):roadCenterLine(road);
 return {marking,centerSlot:Boolean(road.materials?.centerLane)||lanePaint==='divider'||centerPaint==='center',
  cropCenter:centerPaint==='divider'&&!road.materials?.centerLane||centerPaint==='center'&&separate,
  nativeRoad:Boolean(lanePaint),nativeCenter:Boolean(centerPaint)};
}

export function finishFor(world,road,slot){
 const side=slot.at(-1),rule=road?.mirrors?.[slot.slice(0,-1)];
 const mirror=rule===side||rule===true&&side==='R';
 const source=mirror?slot.slice(0,-1)+(side==='R'?'L':'R'):slot;
 let config=slot==='ground'?world.groundMaterial:road?.materials?.[source];
 if(source==='wallL'||source==='wallR'){
  const editable=road?.wallLeft!=null||road?.wallRight!=null||road?.wallStyle!=null;
  return {texture:road?.wallStyle==='guardrail'?'metal':'concrete',rotation:0,tileAlong:road?.wallTextureLength??(editable?8:4),
   ...road?.materials?.wall,...config,mirror};
 }
 if(source==='centerLane'&&!config){
  const lane=finishFor(world,road,'road'),hash=lanePairs.get(nativePaintHash(world,lane.texture));
  const texture=hash&&companionTexture(world,hash);
  return texture?{...lane,texture}:lane;
 }
 if(source==='bridgePillar'&&!config)return finishFor(world,road,'bridge');
 if(!config&&source.startsWith('side')&&['trees','grassed'].includes(road?.finish)){
  config=world.groundMaterial??{texture:'grass',rotation:0};
 }
 if(!config){
  let texture=defaults[source]??'asphalt';
  if(source==='road'&&['gravel','gravelOne'].includes(road?.type))texture='gravel';
  if(source==='road'&&['footpath','pedestrian','pedestrianOne','cycleway'].includes(road?.type))texture='pavers';
  if(source==='median'&&road?.medianType==='grass')texture='grass';
  config={texture,rotation:0};
 }
 const lane=source==='road'||source==='centerLane',walk=source==='walkL'||source==='walkR',shoulder=source==='sideL'||source==='sideR';
 if(road&&(lane||walk||shoulder))
  return {...config,tileAcross:config.tileAcross??0,tileAlong:roadTexturePeriod(road,source),mirror};
 return {...config,mirror};
}

function builtinTexture(name){
 const [, ,base,detail]=swatches.find(([id])=>id===name)??swatches[0];
 const canvas=document.createElement('canvas');
 canvas.width=canvas.height=128;
 const ctx=canvas.getContext('2d');
 ctx.fillStyle=base;ctx.fillRect(0,0,128,128);
 let seed=31;
 const rand=()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed/4294967296;};
 for(let i=0;i<2400;i++){
  ctx.fillStyle=i%2?detail:'#192528';ctx.globalAlpha=.075+rand()*.16;
  ctx.fillRect(rand()*128,rand()*128,1+rand()*(name==='gravel'?4:2),1+rand()*2);
 }
 ctx.globalAlpha=.65;ctx.strokeStyle=detail;
 if(['brick','pavers','tile','concrete'].includes(name)){
  const size=name==='concrete'?64:name==='tile'?32:16;
  for(let y=0;y<128;y+=size){
   ctx.beginPath();ctx.moveTo(0,y);ctx.lineTo(128,y);ctx.stroke();
   for(let x=name==='brick'&&((y/size)%2)?size:0;x<128;x+=size*2){
    ctx.beginPath();ctx.moveTo(x,y);ctx.lineTo(x,y+size);ctx.stroke();
   }
  }
 }
 if(name==='metal')for(let i=0;i<128;i+=16)ctx.fillRect(i,0,2,128);
 if(name==='zebra'){
  ctx.strokeStyle=detail;ctx.globalAlpha=.95;ctx.lineWidth=24;
  for(let y=-128;y<=256;y+=128){ctx.beginPath();ctx.moveTo(0,y+24);ctx.lineTo(128,y+88);ctx.stroke();}
  ctx.fillStyle=detail;ctx.fillRect(2,0,4,128);ctx.fillRect(122,0,4,128);
 }
 return new T.CanvasTexture(canvas);
}

function mapFor(id,world){
 const asset=textureData(world,id),custom=asset?.data;
 const key=custom??id;
 if(maps.has(key))return maps.get(key);
 let map;
 if(custom){
  map=new T.TextureLoader().load(custom,invalidate,undefined,()=>invalidate());
  if(asset.native)map.flipY=false;
 }
 else map=builtinTexture(id);
 map.wrapS=map.wrapT=T.RepeatWrapping;map.colorSpace=T.SRGBColorSpace;map.anisotropy=4;
 maps.set(key,map);return map;
}

export function surfaceMaterial(world,road,slot,vertexColors=false){
 const config=finishFor(world,road,slot);
 const key=config.texture+':'+(textureData(world,config.texture)?.data?.length??0)+':'+vertexColors+':'+(slot==='centerLine');
 if(materials.has(key))return materials.get(key);
 const material=new T.MeshStandardMaterial({map:mapFor(config.texture,world),roughness:.95,side:T.DoubleSide,vertexColors,
  alphaTest:slot==='centerLine'?.25:0,polygonOffset:slot==='centerLine',polygonOffsetFactor:-1});
 materials.set(key,material);return material;
}
export function surfaceTexturePreview(world,id){
 return textureData(world,id)?.data??mapFor(id,world).image.toDataURL();
}
export function roadSurfaceUV(config,row,offset,length,road){
 const across=config.tileAcross>0?config.tileAcross:road.laneWidth;
 const direction=row.textureDirection??1;
 const period=config.tileAlong>0?config.tileAlong:32;
 const phase=row.textureCycles?.road??(row.textureD??row.d)/period;
 return remapUV((offset*direction+row.half)/across,phase+(length-row.d)*direction/period,config);
}

export function laneSurfaceUV(config,u,v,width){
 return remapUV(u*(config.tileAcross>0?width/config.tileAcross:1),v,config);
}

export function roadRibbonUV(config,row,slot,offset,height,vertical,ribbonPosition){
 const station=row.textureD??row.d,direction=row.textureDirection??1;
 if(ribbonPosition){
  const [across,span,laneSide,travel=0,baked=false,crop=false,fraction=0]=ribbonPosition;
  const surface=slot.startsWith('centerLane')?'centerLane':slot;
  const phase=row.textureCycles?.[surface];
  if(laneSide||baked){
   // Mirror U only. All lanes and shoulders use a common longitudinal direction.
   const u=crop ? .25+fraction*.5 : baked ? fraction : across/(config.tileAcross>0?config.tileAcross:Math.max(.001,span));
   return remapUV(u,phase??station/(config.tileAlong>0?config.tileAlong:32),config);
  }
  const walk=slot==='walkL'||slot==='walkR'||slot==='sideL'||slot==='sideR';
  const along=config.tileAlong>0?config.tileAlong:slot==='centerLine'?8:walk?32:4;
  const position=(phase==null?station:phase*along)+travel;
  return markingUV(config,slot==='centerLine'&&direction<0?span-across:across,span,position,along);
 }
 if(slot==='centerLaneL'||slot==='centerLaneR'){
  const left=slot==='centerLaneL',u=left?row.medianLeft-offset:offset-row.medianLeft-row.median;
  return remapUV(u/(config.tileAcross||row.lane),station/(config.tileAlong||32),config);
 }
 const median=slot==='zebra'||slot==='median';
 const across=config.tileAcross>0?config.tileAcross:median?(row.median||1):4;
 const along=config.tileAlong>0?config.tileAlong:4;
 const medianU=offset-row.medianLeft;
 const u=vertical?height:median?(direction<0?row.median-medianU:medianU):offset*direction;
 return remapUV(u/across,row.textureCycles?.[slot]??station/along,config);
}

export function markingUV(config,across,span,d,along=8){
 return remapUV(across/(config.tileAcross>0?config.tileAcross:Math.max(.001,span)),d/(config.tileAlong>0?config.tileAlong:along),config);
}

export function remapUV(u,v,config){
 if(Boolean(config.mirror)!==Boolean(config.flipU))u=-u;
 const radians=(config.rotation??0)*Math.PI/180,c=Math.cos(radians),s=Math.sin(radians);
 return [u*c-v*s,u*s+v*c];
}

export function meshTexturePeriods(geometry,matrix,face){
 const {position,uv}=geometry.attributes,index=geometry.index,base=face*3;
 if(!position||!uv||!Number.isInteger(face)||base<0||base+2>=(index?.count??position.count))return null;
 const corners=[0,1,2].map(i=>index?index.getX(base+i):base+i);
 const [a,b,c]=corners.map(i=>new T.Vector3().fromBufferAttribute(position,i).applyMatrix4(matrix));
 const [i,j,k]=corners,[u,v]=[uv.getX(i),uv.getY(i)];
 const du1=uv.getX(j)-u,dv1=uv.getY(j)-v,du2=uv.getX(k)-u,dv2=uv.getY(k)-v;
 const det=du1*dv2-du2*dv1;
 if(!Number.isFinite(det)||Math.abs(det)<1e-8)return null;
 const first=b.sub(a),second=c.sub(a);
 const across=first.clone().multiplyScalar(dv2).addScaledVector(second,-dv1).divideScalar(det);
 const along=second.clone().multiplyScalar(du1).addScaledVector(first,-du2).divideScalar(det);
 const tileAcross=across.length(),tileAlong=along.length();
 if(!(tileAcross>=.05&&tileAcross<=200&&tileAlong>=.05&&tileAlong<=500))return null;
 if(Math.abs(across.dot(along))>.7*tileAcross*tileAlong)return null;
 return {tileAcross:Number(tileAcross.toFixed(3)),tileAlong:Number(tileAlong.toFixed(3))};
}
