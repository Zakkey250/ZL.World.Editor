import * as T from 'three';
import {controls,cubic,length3,mix,profiles,roadLaneSplit,roadMarkings,roadSection,terrainAt} from './model.js';
import {rowDimensions,roadFinish} from './road-layout.js';
import {finishFor,laneSurfaceUV,remapUV,surfaceMaterial} from './materials.js';

function splitCurve([a,b,c,d],t){
 const ab=mix(a,b,t),bc=mix(b,c,t),cd=mix(c,d,t),l=mix(ab,bc,t),r=mix(bc,cd,t),point=mix(l,r,t);
 return [[a,ab,l,point],[point,r,cd,d]];
}

function gradeOffset(heights,t){
 const index=t*(heights.length-1),a=Math.floor(index),b=Math.min(a+1,heights.length-1);
 return heights[a]+(heights[b]-heights[a])*(index-a);
}

export function frsRoadInput(world,ground=null){
 const owners=world.roads.filter(road=>profiles[road.type]?.[3]!=='fence');
 const nodes=[],roads=[],nodeIds=[],ids=new Map(),members=new Map(),pierGround=[];
 const junctionFor=(road,id)=>{
  const joint=world.junctions?.[id],arm=joint?.arms?.[road.id],turns=arm?.turns;
  return {branchArm:arm?.branchArm??0,crosswalk:arm?.crosswalk??undefined,
   stopLine:arm?.control?arm.control==='stop':undefined,
   turns:turns? ((turns.left!==false?1:0)|(turns.straight!==false?2:0)|(turns.right!==false?4:0))||8:0};
 };
 const putNode=(p,id=null)=>{
  if(id!==null&&ids.has(id))return ids.get(id);
  const index=nodes.length,settings=world.junctions?.[id];
  nodes.push({position:[p[0],p[1]+.17,p[2]],crosswalk:!!settings?.crosswalk,stopLine:settings?.control==='stop',
   radius:settings?.radius??0,junctionStyle:settings?.junctionStyle??0,junctionLength:settings?.junctionLength??60});
  nodeIds.push(id);
  if(id!==null)ids.set(id,index);
  return index;
 };
 for(const [owner,road] of owners.entries()){
  const route=controls(world,road);
  const count=Math.min(128,Math.max(2,Math.ceil(length3(route[0],route[3])/5)));
  const heights=road.groundProfile??(road.drape&&world.landscape!=='source'?
   Array.from({length:count+1},(_,i)=>{
    const [x,y,z]=cubic(route,i/count);return Math.max(0,terrainAt(world,x,z)-y);
   }):[0,0]);
  const structure=profiles[road.type]?.[3],bridge=structure==='bridge',tunnel=structure==='tunnel';
  if(bridge)for(let i=0;i<=count;i++){
   const [x,y,z]=cubic(route,i/count);
   const floor=ground?.(x,y,z)??(world.landscape==='source'?null:terrainAt(world,x,z));
   if(floor!=null&&floor<y-.5)pierGround.push([x,floor,z]);
  }
  const graded=(p,value)=>[p[0],p[1]+value,p[2]];
  let curve=controls(world,road),prev=0,a=putNode(graded(curve[0],heights[0]),road.a),distance=0;
  const section=at=>{
   const value=roadSection(road,at);
   return {width:value.width,...roadLaneSplit(road,Math.round(value.lanes))};
  };
  const dims=rowDimensions(road,0),cut=profiles[road.type]?.[3]==='cut',finish=roadFinish(road);
  const textureLength=finishFor(world,road,'road').tileAlong;
  const profile={owner,sidewalk:dims.walk+dims.side,wall:cut||finish==='barrier',wallHeight:cut?3.4:2.6,
   bridge,deckThickness:road.type==='slabRoad'?1.1:.75,deckStyle:road.type==='viaduct'?1:0,
   pillars:road.type!=='suspension',pillarShape:road.type==='viaduct'?1:0,
   tunnelStyle:tunnel?(road.type==='boxTunnel'?1:2):0,clearance:road.type==='boxTunnel'?6.25:5.2,
   traffic:!['footpath','pedestrian','pedestrianOne','cycleway'].includes(road.type),
   textureLength:textureLength>0?textureLength:32};
  const add=(at,part)=>{
   const start=gradeOffset(heights,prev),end=gradeOffset(heights,at);
   const span=part.map((p,i)=>graded(p,start+(end-start)*i/3));
   const b=putNode(span[3],at===1?road.b:null);
   roads.push({...profile,a,b,c1:graded(span[1],.17),c2:graded(span[2],.17),textureOffset:distance/profile.textureLength,
    start:section(prev),end:section(at),
    junctionA:prev===0?junctionFor(road,road.a):{},junctionB:at===1?junctionFor(road,road.b):{}});
   for(const index of [a,b]){
    if(!members.has(index))members.set(index,new Set());
    members.get(index).add(owner);
   }
   let last=span[0];
   for(let i=1;i<=16;i++){
    const point=cubic(span,i/16);distance+=length3(last,point);last=point;
   }
   a=b;prev=at;
  };
  const cuts=new Set((road.sections??[]).map(s=>s.at).filter(t=>t>0&&t<1));
  for(let i=1;i<heights.length-1;i++)if(Math.abs(heights[i-1]-2*heights[i]+heights[i+1])>1e-6)cuts.add(i/(heights.length-1));
  for(const at of [...cuts].sort((a,b)=>a-b)){
   const [part,rest]=splitCurve(curve,(at-prev)/(1-prev));
   add(at,part);curve=rest;
  }
  add(1,curve);
 }
 return {request:{nodes,roads,pierGround},owners,nodeIds,members};
}

const paintMaterials=new Map();
function paintMaterial(style){
 if(paintMaterials.has(style))return paintMaterials.get(style);
 const canvas=document.createElement('canvas');canvas.width=128;canvas.height=256;
 const c=canvas.getContext('2d');
 c.fillStyle=style==='divider'?'#e6e3d7':'#dfba64';
 if(style==='divider'||style==='dashed')for(let y=0;y<256;y+=64)c.fillRect(0,y,4,32);
 else if(style==='double')c.fillRect(4,0,4,256);
 else if(style==='crosswalk')for(let x=0;x<128;x+=42)c.fillRect(x,8,22,240);
 else c.fillRect(0,0,4,256);
 const map=new T.CanvasTexture(canvas);map.wrapT=T.RepeatWrapping;map.colorSpace=T.SRGBColorSpace;
 const material=new T.MeshBasicMaterial({map,alphaTest:.4,side:T.DoubleSide,polygonOffset:true,polygonOffsetFactor:-2});
 paintMaterials.set(style,material);return material;
}

// Use the FRS section orientation and outer edge, including at bends and junction mouths.
export function frsStreetGrid(samples,step){
 if(samples.length<2)return [];
 let distance=0;
 const stations=samples.map((value,index)=>{
  if(index)distance+=length3(value.slice(0,3),samples[index-1].slice(0,3));
  return distance;
 });
 if(distance<.001)return [];
 const stride=Math.max(step,distance/2048),count=Math.ceil(distance/stride);
 let next=1;
 return Array.from({length:count+1},(_,index)=>{
  const d=Math.min(distance,index*stride);
  while(next<stations.length-1&&stations[next]<=d)next++;
  const a=samples[next-1],b=samples[next],width=stations[next]-stations[next-1];
  const t=width?(d-stations[next-1])/width:1;
  const p=mix(a,b,t),x=a[3]+(b[3]-a[3])*t,z=a[4]+(b[4]-a[4])*t;
  const bank=a[6]+(b[6]-a[6])*t,n=Math.hypot(x,z)||1;
  return {p:[p[0],p[1]-.17,p[2]],nx:x/n,nz:z/n,extent:a[5]+(b[5]-a[5])*t,bank};
 });
}

let lastInput=null,lastOutput=null;
export function buildFrsMeshes(world,build=null,ghost=false,ground=null,exportContacts=false){
 const host=globalThis.chrome?.webview?.hostObjects?.sync;
 if(!build&&!host)return null;
 const {request,owners,nodeIds,members}=frsRoadInput(world,ground);
 if(!request.roads.length)return null;
 const input=JSON.stringify({...request,exportContacts});
 let result;
 try{
  if(build)result=build(input);
  else if(input===lastInput)result=lastOutput;
  else{
   result=JSON.parse(host.frsRoadBuilder.Build(input));
   lastInput=input;lastOutput=result;
  }
 }catch(error){if(build)throw error;return null;}
 if(result.error){if(build)throw Error(result.error);return null;}
 const roads=new Map(),joints=new Map();
 const preview=ghost?new T.MeshBasicMaterial({color:'#66dcf5',transparent:true,opacity:.54,depthWrite:false,side:T.DoubleSide}):null;
 for(const piece of result.pieces){
  const nodeId=nodeIds[piece.node],near=members.get(piece.node),owner=piece.road??near?.values().next().value;
  const road=owners[owner];if(!road)continue;
  const joint=piece.road===undefined&&nodeId!=null&&near?.size>=2;
  const store=joint?joints:roads,key=joint?nodeId:road.id;
  if(!store.has(key)){
   const root=new T.Group();root.name=(joint?'Road_Junction_':'Road_')+key;
   root.userData={layer:'roads',kind:'road',id:road.id,frsRoad:true};
   if(joint)Object.assign(root.userData,{junction:nodeId,branch:near.size>=3,roads:[...near].map(i=>owners[i].id)});
   store.set(key,root);
  }
  const root=store.get(key);
  for(const group of piece.groups){
   const lane=group.texture==='ZL_LANE_CENTRE'||group.texture==='ZL_LANE_INNER';
   const crossing=group.texture==='RDP_INTERSECT_AA_WH';
   const slot=({ZL_WALK:'walkL',ZL_WALL:'wall',ZL_BRIDGE:'bridge',ZL_TUNNEL:'tunnelRoof'})[group.texture]??'road';
   const config=finishFor(world,road,slot==='tunnelRoof'?'tunnel':slot);
   const vertices=group.vertices,positions=[],normals=[],uv=[],paintUV=[];
   for(let i=0;i<vertices.length;i+=8){
    positions.push(vertices[i],vertices[i+1],vertices[i+2]);normals.push(vertices[i+3],vertices[i+4],vertices[i+5]);
    const u=vertices[i+6],v=1-vertices[i+7]-(lane?piece.textureOffset??0:0);
    uv.push(...(lane?laneSurfaceUV(config,u,v,road.laneWidth):remapUV(u,v,config)));
    paintUV.push(u,v);
   }
   const geom=new T.BufferGeometry();
   geom.setAttribute('position',new T.Float32BufferAttribute(positions,3));
   geom.setAttribute('normal',new T.Float32BufferAttribute(normals,3));
   geom.setAttribute('uv',new T.Float32BufferAttribute(uv,2));geom.setIndex(group.indices);
   const mesh=new T.Mesh(geom,preview??surfaceMaterial(world,road,slot==='tunnelRoof'?'tunnel':slot));
   mesh.receiveShadow=true;mesh.userData={slot,ownMaterial:!!preview&&root.children.length===0};root.add(mesh);
   if(slot==='tunnelRoof')mesh.userData.layer='tunnelRoof';
   if(!ghost&&(crossing||lane&&roadMarkings(road))){
    const style=crossing?'crosswalk':group.texture==='ZL_LANE_CENTRE'?(road.centerLine??'solid'):'divider';
    if(style==='none')continue;
    const marking=new T.BufferGeometry();marking.setAttribute('position',geom.attributes.position);
    marking.setIndex(geom.index);marking.setAttribute('uv',new T.Float32BufferAttribute(paintUV,2));
    const stripe=new T.Mesh(marking,paintMaterial(style));stripe.userData.slot='line';root.add(stripe);
   }
  }
 }
 const samples=new Map();
 for(const frame of result.frames??[]){
  const id=owners[frame.road]?.id;
  if(!id)continue;
  if(!samples.has(id))samples.set(id,[]);
  for(const row of frame.samples)samples.get(id).push(row);
 }
 return {roads,joints,samples,contacts:result.contacts??[],claimedJoints:new Set(nodeIds.filter((id,i)=>id!=null&&members.get(i)?.size>=2))};
}
