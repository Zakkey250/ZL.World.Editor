import * as T from 'three';
import {sanJuanSection} from './san-juan.js';
import {connectedFaces,facesInFrustum,patchGeometry} from './selection.js';
import {surfaceMaterial,meshTexturePeriods} from './materials.js';
import {classificationFor,classificationLayerForRun} from './object-types.js';
import {packedModelRuns,singleModelSelection} from './model-selection.js';
import {WorldMotion} from './world-motion.js';
import {PageDecoder} from './page-decoder.js';
import {InstalledVisibility,installedBackdrop,tunnelCeiling} from './world-visibility.js';
import {CoastalLod} from './coastal-lod.js';
import {installedBarrierBatches} from './barrier-meshes.js';

export const layerDefs = [
 ['terrain','地形','mountain','#8b926d'],
 ['roads','道路','route','#65676b'],
 ['buildings','建物','building-2','#9f9383'],
 ['props','小道具・可動物','traffic-cone','#a88e76'],
 ['plants','植生','trees','#66784a'],
 ['signs','標識','signpost','#a49c77'],
 ['water','水面','waves','#59828d'],
 ['backdrop','背景・遠景','image','#8493a2'],
 ['shadows','焼き込み影','sun-moon','#3c3431'],
 ['race','レース境界','construction','#8cbacc'],
 ['barrierWalls','既設バリアウォール','fence','#a3a39a'],
 ['assetLibrary','UG2の未配置モデル','boxes','#9f9383'],
 ['carp','共通道路網（CARP）','waypoints'],
 ['grid','沿道グリッド','grid-2x2'],
 ['tunnelRoof','トンネル天井','layers','#8a8276'],
 ['carpRace','CARP · レース・AI用経路','route'],
 ['carpTraffic','CARP · 一般車の車線','traffic-cone']
];

const meshLayers = [...layerDefs.slice(0,10),null,...layerDefs.slice(10,12),layerDefs.find(layer=>layer[0]==='tunnelRoof'),
 ['roadMarkings','','','#ffffff'],layerDefs[0]];
const placementGroundLayer=10;
const hprBaseTerrainBatch=15;
const placementGroundMaterial=new T.MeshBasicMaterial({side:T.DoubleSide});
const textureFormats = new Map([
 [0x31545844,T.RGBA_S3TC_DXT1_Format],
 [0x33545844,T.RGBA_S3TC_DXT3_Format],
 [0x35545844,T.RGBA_S3TC_DXT5_Format]
]);
function installedLayer(name,section,geometry){
 if(/(?:tun(?:nel)?[_-]?(?:roof|ceil)|(?:roof|ceil)[_-]?tun(?:nel)?)/i.test(name))return 'tunnelRoof';
 const {min,max}=geometry.boundingBox;
 if(Math.max(max.x-min.x,max.z-min.z)>1250&&max.y-min.y>140&&/hills|mountain|rock|cliff/i.test(name))return 'backdrop';
 if(/sky|panorama|\bpan_|_pan_|horizon/i.test(name))return 'backdrop';
 if(/water|ocean|canalwater/i.test(name))return 'water';
 if(/^sfx_trackbarrier|racewall/i.test(name))return 'barrierWalls';
 if(/guardrail/i.test(name))return 'roads';
 if(/fence|barricade/i.test(name))return 'props';
 if(/tree|bush|leaves|foliage|hedge|palm[_0-9]/i.test(name))return 'plants';
 if(/sign|billboard|banner/i.test(name))return 'signs';
 if(/asphalt|road|pavement|tarmac|street|rumblestrip|crosswalk|curb|lane_|^rd_/i.test(name))return 'roads';
 if(/terrain|ground|^trn_|grass|gravel|soil|rockface|hillside|sand/i.test(name))return 'terrain';
 return section.backdrop?'backdrop':'buildings';
}

function* installedBatches(scene,section,names,tunnels=[],frontOnlyDraws=[],runs=[]){
 if(scene.section!==section.id)throw Error('W2C section ID');
 const frontOnly=new Set(frontOnlyDraws);
 for(const data of scene.clusters){
  const position=new T.BufferAttribute(data.positions,3),normal=new T.BufferAttribute(data.normals,3),
   uv=new T.BufferAttribute(data.uv,2),color=new T.BufferAttribute(data.colors,3);
  for(const draw of data.draws)draw.worldFrontOnly=frontOnly.has(draw.ordinal);
  const materials=Map.groupBy(data.draws,draw=>draw.hash+':'+Number(draw.blend)+':'+Number(draw.worldFrontOnly));
  for(const draws of materials.values()){
   const {hash,blend}=draws[0],name=names[hash]??'';
   const indices=new Uint16Array(draws.reduce((total,item)=>total+item.size,0));
   let at=0;
   for(const draw of draws){
    indices.set(data.indices.subarray(draw.first,draw.first+draw.size),at);draw.batchStart=at;at+=draw.size;
    draw.backdrop=installedBackdrop(section.id,draw,name);
    draw.roof=tunnelCeiling(section.id,draw,name,data.positions,data.indices,tunnels);
   }
   const geometry=new T.BufferGeometry();
   geometry.setAttribute('position',position);geometry.setAttribute('normal',normal);
   geometry.setAttribute('uv',uv);geometry.setAttribute('color',color);
   geometry.setIndex(new T.BufferAttribute(indices,1));
   const box=new T.Box3(),point=new T.Vector3();
   for(const index of indices)box.expandByPoint(point.fromBufferAttribute(position,index));
   geometry.boundingBox=box;geometry.boundingSphere=box.getBoundingSphere(new T.Sphere());
   const layer=installedLayer(name,section,geometry);
   yield {name:layer,hash,blend,geometry,draws,modelRuns:packedModelRuns(runs,data.cluster,draws,layer)};
  }
 }
}

// WebGL drivers without S3TC upload the same DXT1/3/5 blocks as RGBA pixels.
function decodeDxt(bytes, width, height, format) {
 if(format===0x41424752)return bytes.slice(0,width*height*4);
 const output = new Uint8Array(width * height * 4);
 const source = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
 const dxt1 = format === 0x31545844, dxt3 = format === 0x33545844;
 const expand565 = c => [Math.round((c >> 11) * 255 / 31), Math.round((c >> 5 & 63) * 255 / 63), Math.round((c & 31) * 255 / 31)];
 for(let y=0,offset=0;y<height;y+=4)for(let x=0;x<width;x+=4,offset+=dxt1?8:16){
  const colorsAt=offset+(dxt1?0:8), first=source.getUint16(colorsAt,true), second=source.getUint16(colorsAt+2,true);
  const a=expand565(first),b=expand565(second), clear=dxt1&&first<=second;
  const colors=[a,b,a.map((v,i)=>clear?(v+b[i])/2:(2*v+b[i])/3),clear?[0,0,0]:a.map((v,i)=>(v+2*b[i])/3)];
  const selectors=source.getUint32(colorsAt+4,true);
  const aa=bytes[offset], ab=bytes[offset+1], alpha=[aa,ab];
  for(let i=1;i<=6;i++)alpha.push(aa>ab?Math.round(((7-i)*aa+i*ab)/7):
   i<=4?Math.round(((5-i)*aa+i*ab)/5):i===5?0:255);
  const alphaBitsLow=!dxt1&&!dxt3?source.getUint32(offset+2,true):0;
  const alphaBitsHigh=!dxt1&&!dxt3?source.getUint16(offset+6,true):0;
  for(let n=0;n<16;n++){
   const px=x+n%4,py=y+(n>>2);
   if(px>=width||py>=height)continue;
   const sel=selectors>>>(2*n)&3;
   const i=(py*width+px)*4;
   output.set(colors[sel],i);
   const nibble=(bytes[offset+(n>>1)]>>(4*(n&1)))&15;
   const shift=3*n, lookup=shift<=29?alphaBitsLow>>>shift&7:shift===30?
    ((alphaBitsLow>>>30)|((alphaBitsHigh&1)<<2)):alphaBitsHigh>>>(shift-32)&7;
   output[i+3]=dxt1?(clear&&sel===3?0:255):dxt3?nibble*17:alpha[lookup];
  }
 }
 return output;
}

function* geometryBatches(buffer){
 const read=new DataView(buffer),count=read.getUint32(0,true);
 let offset=4;
 for(let i=0;i<count;i++){
  const flags=read.getUint32(offset,true),layer=flags&255,detailSection=((flags>>>8)&0x1fffff)-1,hash=read.getUint32(offset+4,true);
  const opacity=(flags>>>29)&3,hasMaps=Boolean(flags>>>31);
  const vertices=read.getUint32(offset+8,true),indices=read.getUint32(offset+12,true);
  offset+=16;
  const stride=hasMaps?7:5;
  if((!meshLayers[layer]&&layer!==placementGroundLayer)||offset+(hasMaps?36:0)+vertices*stride*4+indices*4>buffer.byteLength)throw Error('section geometry');
  const maps=hasMaps?{
   hashes:Array.from({length:3},(_,j)=>read.getUint32(offset+4*j,true)),
   repeat:Array.from({length:6},(_,j)=>read.getFloat32(offset+12+4*j,true))
  }:null;
  if(maps)offset+=36;
  const geometry=new T.BufferGeometry(),points=new T.InterleavedBuffer(new Float32Array(buffer,offset,vertices*stride),stride);
  geometry.setAttribute('position',new T.InterleavedBufferAttribute(points,3,0));
  geometry.setAttribute('uv',new T.InterleavedBufferAttribute(points,2,3));
  if(maps)geometry.setAttribute('criterionUv',new T.InterleavedBufferAttribute(points,2,5));
  offset+=vertices*stride*4;
  geometry.setIndex(new T.BufferAttribute(new Uint32Array(buffer,offset,indices),1));
  offset+=indices*4;
  geometry.computeBoundingSphere();
  geometry.computeBoundingBox();
  yield {layer,hash,geometry,detailSection,opacity,maps};
 }
 if(offset!==buffer.byteLength)throw Error('section length');
}

function applyCriterionMaps(material,maps,images){
 const [second,third,mask]=images;
 const base=material.map;
 if(!base||!(second||third||mask))return;
 const original=material.onBeforeCompile,cache=material.customProgramCacheKey();
 const [u1,u2,u3,v1,v2,v3]=maps.repeat;
 const pixel=mask?
  'vec3 weights = texture2D(crMask, crUv).rgb;\n'+
  'weights = vec3(1.0 - clamp(weights.r + weights.g, 0.0, 1.0), weights.r, weights.g);\n'+
  'weights /= max(1.0, weights.x + weights.y + weights.z);\n'+
  'vec3 c1 = texture2D(map, vMapUv * crRepeat1).rgb;\n'+
  'vec3 c2 = texture2D(crSecond, vMapUv * crRepeat2).rgb;\n'+
  'vec3 c3 = texture2D(crThird, vMapUv * crRepeat3).rgb;\n'+
  'diffuseColor.rgb *= c1 * weights.x + c2 * weights.y + c3 * weights.z;':
  'vec3 albedo = texture2D(map, vMapUv).rgb;\n'+
  'vec3 detail = texture2D(crSecond, crUv).rgb;\n'+
  'diffuseColor.rgb *= albedo * mix(vec3(1.), detail * 1.65, .32);';
 material.customProgramCacheKey=()=>cache+(mask?'|criterion-terrain':'|criterion-road');
 material.onBeforeCompile=(shader,renderer)=>{
  original.call(material,shader,renderer);
  Object.assign(shader.uniforms,{
   crSecond:{value:second??base}, crThird:{value:third??base}, crMask:{value:mask},
   crRepeat1:{value:new T.Vector2(u1,v1)},crRepeat2:{value:new T.Vector2(u2,v2)},crRepeat3:{value:new T.Vector2(u3,v3)}
  });
  shader.vertexShader='attribute vec2 criterionUv; varying vec2 crUv;\n'+shader.vertexShader.replace(
   '#include <uv_vertex>','#include <uv_vertex>\ncrUv = criterionUv;');
  shader.fragmentShader='varying vec2 crUv; uniform sampler2D crSecond, crThird, crMask;\n'+
   'uniform vec2 crRepeat1, crRepeat2, crRepeat3;\n'+shader.fragmentShader.replace(
    '#include <map_fragment>','#ifdef USE_MAP\n'+pixel+'\n#endif');
 };
}

function vertexShadow(geometry,material){
 const uv=geometry.getAttribute('uv'),colors=new Float32Array(uv.count*4);
 for(let i=0;i<uv.count;i++)colors[4*i+3]=T.MathUtils.clamp(uv.getX(i),0,1);
 geometry.setAttribute('color',new T.BufferAttribute(colors,4));
 material.color.set('#ffffff');
 Object.assign(material,{vertexColors:true,transparent:true,depthWrite:false,forceSinglePass:true});
}

export async function loadGameAsset(host,token,hash,preview=false,operation='mwAsset',keepOrigin=false,selectBatch=null){
 const buffer=await host(operation,{token,key:hash});
 if(!buffer)throw Error('モデルを読み込めません');
 const mesh=new T.Group(),maps=new Map();
 const texture=key=>{
  if(!key)return null;
  if(!maps.has(key))maps.set(key,host('mwTexture',{token,key}).then(data=>{
   if(!data)return null;
   const header=new DataView(data),width=header.getUint32(0,true),height=header.getUint32(4,true);
   const image=document.createElement('canvas');image.width=width;image.height=height;
   const pixels=decodeDxt(new Uint8Array(data,20),width,height,header.getUint32(8,true));
   image.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(pixels.buffer),width,height),0,0);
   const size=preview?Math.min(1,192/Math.max(width,height)):1;
   const canvas=size===1?image:document.createElement('canvas');
   if(size!==1){canvas.width=Math.max(1,Math.round(width*size));canvas.height=Math.max(1,Math.round(height*size));canvas.getContext('2d').drawImage(image,0,0,canvas.width,canvas.height);}
   const map=new T.CanvasTexture(canvas);
   map.flipY=false;map.wrapS=map.wrapT=T.RepeatWrapping;map.colorSpace=T.SRGBColorSpace;
   return {map,alpha:header.getUint32(12,true)};
  }));
  return maps.get(key);
 };
 try{
  for(const {layer,hash,geometry} of geometryBatches(buffer)){
   const layerName=meshLayers[layer]?.[0];
   if(!layerName||selectBatch&&!selectBatch(layerName,hash)){geometry.dispose();continue;}
   const material=new T.MeshBasicMaterial({color:meshLayers[layer][3],side:T.DoubleSide});
   const part=new T.Mesh(geometry,material);
   if(selectBatch)part.userData.batch=layerName+':'+hash;
   mesh.add(part);
   const image=await texture(hash);
   if(image){
    material.map=image.map;material.color.set('#ffffff');
    material.alphaTest=image.alpha===1||layer===4&&image.alpha<2?.42:0;
    material.transparent=image.alpha>=2;material.depthWrite=!material.transparent;
    if(image.alpha===3)material.blending=T.AdditiveBlending;
   }
  }
  const bounds=new T.Box3().setFromObject(mesh);
  if(bounds.isEmpty())throw Error('表示できるメッシュがありません');
  const pivot=bounds.getCenter(new T.Vector3());pivot.y=bounds.min.y;if(!keepOrigin)mesh.position.sub(pivot);
  const group=new T.Group();group.add(mesh);group.userData.bounds=new T.Box3().setFromObject(group);
  group.userData.sourcePivot=pivot.toArray();
  return group;
 }catch(error){disposeGameAsset(mesh);throw error;}
}

export function disposeGameAsset(root){
 const maps=new Set();
 root.traverse(mesh=>{
  if(!mesh.isMesh)return;
  mesh.geometry.dispose();mesh.material.dispose();
  if(mesh.material.map)maps.add(mesh.material.map);
 });
 for(const map of maps)map.dispose();
}

export class RockportView {
 constructor(view, onProgress, host, linked=false){
  this.view=view;
  this.onProgress=onProgress;
  this.host=host;
  this.linked=linked;
  this.groups=new Map();
  this.queue=[];
  this.materials=new Map();
  this.animationFrames=new Map();
  this.requests=[];
  this.loading=0;
  this.activeTextures=0;
  this.failures=new Set();
  this.retried=new Set();
  this.meshes=new Map();
  this.patches=new Map();
  this.session=null;this.wanted=new Set();
  this.range=0;this.sectionLimit=64;
  this.root=new T.Group();
  this.view.scene.add(this.root);this.motion=new WorldMotion(this,loadGameAsset,disposeGameAsset);
  this.previewFrustum=new T.Frustum();this.previewMatrix=new T.Matrix4();
  this.decoder=new PageDecoder();this.texturePool=new Map();
  this.coast=null;
 }

 open(catalog){
  clearTimeout(this.timer);
  this.timer=null;
  this.motion.clear();this.motion.root.visible=false;
  this.policy=null;this.policyToken=null;this.coast?.dispose();this.coast=null;
  for(const frame of this.animationFrames.values())frame.texture?.dispose();
  this.animationFrames.clear();
  this.session=catalog;
  this.classificationGame=catalog?.worldPort||catalog?.world?'world':catalog?.w2c?'w2c':catalog?.hpr?'hpr':catalog?.mw2012?'mw2012':catalog?.carbon?'carbon':catalog?.ug2?'ug2':catalog?.undercover?'undercover':'mw';
  this.packed=Boolean(catalog?.w2c||catalog?.worldPort);
  this.materialFlags=null;
  this.raceWallTextures=new Set(catalog?.raceWallTextures);
  this.hiddenTextures=new Set(catalog?.hiddenTextures);
  this.sections=new Map(catalog?.sections.map(section=>[section.id,section]));
  this.queue=[];
  this.wanted=new Set();
  this.failures.clear();
  this.retried.clear();
  for(const id of this.groups.keys())this.remove(id);
  this.report();
  if(catalog?.worldPort)void this.prepareVisibility();
 }

 schedule(){
  if(!this.session||!this.root.visible||this.timer!==null)return;
  this.timer=setTimeout(()=>{this.timer=null;this.update();},85);
 }

 async prepareVisibility(){
  const session=this.session;
  if(!this.packed||this.policyToken===session.token)return;
  this.policyToken=session.token;
  try{
   const data=await this.host('mwRenderPolicy',session.token);
   if(this.session!==session||!data)return;
   this.materialFlags=data.materials;
   this.policy=new InstalledVisibility(data,this.sections);
   this.applyLayers();
   this.schedule();
   if(data.coast){
    const bytes=await this.read('mwCoast',0);
    if(this.session===session&&bytes){
     this.coast=new CoastalLod(bytes,data.coast,this.view,texture=>this.makeTexture(texture));
     this.schedule();
    }
   }
  }catch(error){
   if(this.session===session)this.policyToken=null;
   console.warn('World visibility',error.message);
  }
 }

 update(){
  if(!this.session)return;
  const {focus,span,canvas}=this.view;
  const camera=this.view.camera;
  const eye=this.linked?this.root.worldToLocal(focus.clone()):this.gamePreview?camera.position:focus;
  const policy=this.gamePreview?this.policy:null;
  if(this.gamePreview){
   this.previewFrustum.setFromProjectionMatrix(this.previewMatrix.multiplyMatrices(camera.projectionMatrix,camera.matrixWorldInverse));
   policy?.update(eye,this.previewFrustum,this.view.focus);
  }
  this.coast?.update(eye,policy,this.view.layerVisible('backdrop'));
  const widthFactor=.5+.47*canvas.clientWidth/canvas.clientHeight;
  const reach=this.gamePreview?Math.max(this.gameRange??2200,Math.min(12000,span*widthFactor)):this.range||Math.min(3600,Math.max(650,span*widthFactor));
  const zoning=this.gamePreview&&!policy?this.motion.visibleSections(eye):null,fromSource=zoning?new Set(zoning):null;
  const eligible=this.session.sections.filter(section=>section.id>=0&&(!this.omitSanJuan||!sanJuanSection(section.id))&&
   (!section.libraryOnly||!this.gamePreview&&this.view.layerVisible('assetLibrary'))&&
   (!section.backdrop||this.view.layerVisible('backdrop'))&&(!policy||section.native||policy.candidates.has(section.id))&&
   (!fromSource||this.packed||fromSource.has(section.id)));
  const useDrawBounds=!this.gamePreview;
  const near=useDrawBounds?[]:eligible
   .map(section=>{
    const b=section.bounds;
    const x=b?Math.max(b[0],Math.min(b[3],eye.x)):section.x,z=b?Math.max(b[2],Math.min(b[5],eye.z)):section.z;
    const center=(section.x-eye.x)**2+(section.z-eye.z)**2;
    const extent=b?Math.max(b[3]-b[0],b[5]-b[2]):0;
    const penalty=extent>1250?Math.min(900,extent*.12)**2:0;
    const distance=(x-eye.x)**2+(z-eye.z)**2;
    return [section,policy&&!section.native?distance:distance+(b?center*.025+penalty:0)];
   })
   .filter(([section,d])=>policy&&!section.native||d<=reach**2).sort((a,b)=>a[1]-b[1]);
  const limit=this.gamePreview?Math.max(128,this.sectionLimit):this.sectionLimit;
  const ids=useDrawBounds?this.sectionsInView(camera,eye,eligible,reach):(policy?near:near.slice(0,limit)).map(([section])=>section.id);
  if(this.gamePreview){
   this.motion.root.visible=true;
   this.motion.updateVisible(eye,policy?.forward??reach,this.previewFrustum,policy?.zone?.sections??fromSource);
  }
  if(this.session.sections.some(section=>section.id===-1)&&this.view.layerVisible('backdrop')&&(!this.linked||ids.length))ids.push(-1);
  if(this.session.barriers&&this.view.layerVisible('barrierWalls')&&(!this.linked||ids.length))ids.push(-2);
  const firstLinkedWindow=this.placementId&&!this.wanted.size&&ids.length;
  this.wanted=new Set(ids);
  if(firstLinkedWindow)this.view.nativeContacts.invalidateSources();
  let resident=0;
  const now=performance.now();
  for(const [id,page] of this.groups){
   const wanted=this.wanted.has(id);
   page.root.visible=wanted;
   if(wanted){page.lastUsed=now;continue;}
   resident+=page.bytes??0;
   if(!page.ready||now-page.lastUsed>2500||resident>128*1024*1024)this.remove(id);
  }
  this.queue=ids.filter(id=>!this.groups.has(id)&&!this.failures.has(id));
  this.applyLayers();
  this.load();
  this.report();
  this.view.invalidate();
 }
 sectionsInView(camera,eye,sections,reach){
  const frustum=this.previewFrustum.setFromProjectionMatrix(this.previewMatrix.multiplyMatrices(
   camera.projectionMatrix,camera.matrixWorldInverse).multiply(this.root.matrixWorld));
  const box=new T.Box3(),near=[],visible=[];
  const localReach=reach/this.root.scale.x;
  for(const section of sections){
   const b=section.drawBounds??section.bounds??[section.x-100,section.y-40,section.z-100,section.x+100,section.y+80,section.z+100];
   box.min.fromArray(b);box.max.fromArray(b,3);
   const dx=Math.max(box.min.x-eye.x,0,eye.x-box.max.x),dz=Math.max(box.min.z-eye.z,0,eye.z-box.max.z);
   const distance=dx*dx+dz*dz;
   const center=(section.x-eye.x)**2+(section.z-eye.z)**2;
   const row=[section.id,distance+center*.01];
   if(frustum.intersectsBox(box))visible.push(row);
   else if(distance<=localReach**2)near.push(row);
  }
  const limit=this.linked?this.view.rockport.sectionLimit:this.sectionLimit;
  const budget=this.session.hpr||this.session.mw2012?Math.min(24,limit):Math.max(limit,Math.min(visible.length,256));
  visible.sort((a,b)=>a[1]-b[1]);near.sort((a,b)=>a[1]-b[1]);
  return [...visible,...near].slice(0,budget).map(([id])=>id);
 }

 report(){
  this.view.onSectionChange?.();
  if(!this.session){this.onProgress(null);return;}
  const loaded=[...this.wanted].filter(id=>this.groups.get(id)?.ready).length;
  const failed=[...this.failures].filter(id=>this.wanted.has(id)).length;
  this.onProgress({loaded, wanted:this.wanted.size, failed, w2c:this.session.w2c,world:this.session.world,worldPort:this.session.worldPort,
   united:this.session.united,hpr:this.session.hpr,mw2012:this.session.mw2012,carbon:this.session.carbon,ug2:this.session.ug2,undercover:this.session.undercover});
 }

 read(kind,key){
  return this.host(kind,{token:this.session.token,key});
 }

 load(){
  while(this.loading<(this.packed?this.decoder.limit:3)&&this.queue.length){
   const id=this.queue.shift();
   const page={id,root:new T.Group(),materials:[],ready:false,lastUsed:performance.now()};
   this.groups.set(id,page);
   this.loading++;
   this.read(id===-2?'mwBarriers':'mwSection',id)
    .then(async data=>{
     if(this.groups.get(id)!==page)return;
     if(!data)throw Error('section missing');
     page.bytes=data.byteLength*3;
     const unpacked=this.packed&&id!==-2?await this.decoder.decode(data):data;
     if(this.groups.get(id)!==page)return;
     if(unpacked.clusters)page.bytes=unpacked.clusters.reduce((sum,c)=>sum+
      c.positions.byteLength+c.normals.byteLength+c.uv.byteLength+c.colors.byteLength+c.indices.byteLength*2,0);
     if(id>=0){
      let metadata;
      try{metadata=await this.host('mwModelRuns',{token:this.session.token,section:id});}
      catch(error){page.selectionError=error.message;metadata={runs:[],game:this.classificationGame};}
      if(this.groups.get(id)!==page)return;
      page.modelRuns=metadata.runs;this.classificationGame=metadata.game;
     }
     (id===-1&&!this.linked?this.view.backgroundScene:this.root).add(page.root);
     this.decode(unpacked,page);
     page.ready=true;
     this.retried.delete(id);
     if(this.session.hpr)this.applyLayers();
     else this.applyPageLayers(page,this.gamePreview?this.policy:null);
     this.view.invalidate();
    })
    .catch(error=>{
     if(this.groups.get(id)!==page)return;
     this.remove(id);
     if(this.wanted.has(id)&&!this.retried.has(id)){
      this.retried.add(id);
      this.queue.unshift(id);
      return;
     }
     this.failures.add(id);
     console.warn('Rockport section',id,error.message);
    })
    .finally(()=>{
     this.loading--;this.report();this.load();
     if(!this.linked&&!this.loading&&!this.queue.length)this.view.refreshGroundStructures();
    });
  }
 }

 decode(buffer,page){
  if(page.id===-2){
   let i=0;
   for(const {hash,geometry} of installedBarrierBatches(buffer)){
    this.addBatch(page,'barrierWalls',hash,geometry,'w2c:barrier:'+i++);
   }
   return;
  }
  const section=this.sections.get(page.id);
  if(this.packed){
   let i=0;
   const source=this.session.worldPort?'world-port':'w2c';
   const frontOnly=this.session.worldPort?this.session.frontOnlyDraws?.[page.id]:undefined;
   for(const {name,hash,blend,geometry,draws,modelRuns} of installedBatches(buffer,section,this.session.textureNames,this.session.tunnels,frontOnly,page.modelRuns))
    this.addBatch({...page,modelRuns},name,hash,geometry,source+':'+page.id+':'+i++,blend,true,draws);
   return;
  }
  const usedKeys=new Map();let batchOrdinal=0;
  for(const {layer,hash,geometry:geom,detailSection,opacity,maps} of geometryBatches(buffer)){
   const sourceBatch=batchOrdinal++;
   if(layer===placementGroundLayer){page.ground=new T.Mesh(geom,placementGroundMaterial);continue;}
   const baseTerrain=layer===hprBaseTerrainBatch;
   const name=meshLayers[layer][0];
   const baseKey=page.id+':'+(baseTerrain?'baseTerrain':name)+':'+hash+(detailSection>=0?':'+detailSection:'');
   const count=usedKeys.get(baseKey)??0;usedKeys.set(baseKey,count+1);
   const renderKey=count?baseKey+':'+count:baseKey;
   this.addBatch({...page,sourceBatch},name,hash,geom,renderKey,false,false,null,detailSection,opacity,maps);
  }
 }

 addBatch(page,name,hash,geometry,renderKey,blend=false,installed=false,draws=null,detailSection=-1,opacity=0,maps=null){
  if(this.hiddenTextures?.has(hash)){geometry.dispose();return;}
  if(this.placementId)renderKey='world:'+this.placementId+':'+renderKey;
  const bridge=page.id===1855&&draws?.some(draw=>draw.owner===0xfffffffd||draw.owner===0xfffffffc);
  const frontOnly=draws?.[0]?.worldFrontOnly===true;
  const backdropOnly=name==='backdrop'||Boolean(draws?.every(draw=>draw.backdrop));
  const backdropDraws=draws?.filter(draw=>draw.backdrop)??[];
  const key=name+':'+hash+(installed?':'+Number(blend):'')+(bridge?':bridge':'')+
   (opacity?':'+opacity:'')+(maps?':'+maps.hashes.join(',')+':'+maps.repeat.join(','):'')+
   (frontOnly?':front-only':'')+(backdropOnly?':backdrop-side':'');
  page.materials.push(key);
  const color=layerDefs.find(layer=>layer[0]===name)?.[3]??'#ffffff';
  const mesh=new T.Mesh(geometry,this.acquireMaterial(key,name,hash,color,blend,installed,opacity,maps,frontOnly));
  if(this.session.undercover&&name==='shadows'&&!hash)vertexShadow(geometry,mesh.material);
  mesh.userData={layer:name,key:renderKey,hash,detailSection,section:page.id};
  const modelRuns=page.modelRuns?.filter(run=>run.Batch>=0?run.Batch===page.sourceBatch:
   run.Layer.toLowerCase()===name.toLowerCase()&&run.Texture===hash)??[];
  const entry={mesh,original:geometry,material:mesh.material,defaultSide:mesh.material.side,faceMap:null,patches:null,
   draws,bridge,frontOnly,backdropOnly,backdropDraws,modelRuns,selectionError:page.selectionError};
  page.root.add(mesh);
  this.meshes.set(renderKey,entry);
  this.updateMesh(entry);
  if(name==='shadows'||name==='roadMarkings')mesh.renderOrder=2;
  if(name==='backdrop'&&this.session.mw2012)mesh.renderOrder=-100;
 }

 acquireMaterial(key,layer,hash,color,blend=false,installed=false,opacity=0,maps=null,frontOnly=false){
  let entry=this.materials.get(key);
  if(!entry){
   const legacySurface=!installed&&!this.session.carbon&&!this.session.ug2&&!this.session.undercover&&
    !this.session.hpr&&!this.session.mw2012&&['backdrop','terrain','roads','buildings'].includes(layer);
   const side=frontOnly||legacySurface||(this.session.worldPort&&!blend)?T.FrontSide:T.DoubleSide;
   const material=new T.MeshBasicMaterial({color,side,vertexColors:installed,transparent:blend,depthWrite:!blend});
   if(installed&&blend&&hash)material.visible=false;
   if(layer==='roadMarkings')Object.assign(material,{visible:false,depthWrite:false,transparent:true,
    alphaTest:.15,polygonOffset:true,polygonOffsetFactor:-2,polygonOffsetUnits:-3});
   if(layer==='backdrop'&&this.session.mw2012)material.depthWrite=false;
   const additive={value:0};
   if(layer==='terrain')this.view.terrainCut.attach(material);
   if(!['shadows','backdrop'].includes(layer)){
    const original=material.onBeforeCompile,cache=material.customProgramCacheKey.bind(material),key=cache();
    material.customProgramCacheKey=()=>key+'|sunset';
    material.onBeforeCompile=(shader,renderer)=>{
     original.call(material,shader,renderer);
     shader.uniforms.zlSunsetTint=this.view.sunsetTint;
     shader.fragmentShader='uniform vec3 zlSunsetTint;\n'+shader.fragmentShader.replace('#include <map_fragment>',
      '#include <map_fragment>\ndiffuseColor.rgb*=zlSunsetTint;');
    };
   }
   if(installed&&blend){
    const original=material.onBeforeCompile,cacheKey=material.customProgramCacheKey();
    material.customProgramCacheKey=()=>cacheKey+'|additive-fog';
    material.onBeforeCompile=(shader,renderer)=>{
     original.call(material,shader,renderer);
     shader.uniforms.zlAdditive=additive;
     shader.fragmentShader='uniform float zlAdditive;\n'+shader.fragmentShader.replace('#include <fog_fragment>',
      '#include <fog_fragment>\n#ifdef USE_FOG\ngl_FragColor.rgb-=fogColor*(fogFactor*zlAdditive);\n#endif');
    };
   }
   entry={material,refs:0,hash,layer,baseMap:null,additive};
   this.materials.set(key,entry);
   if(hash){
    this.requests.push({key,entry,hash,layer,opacity,maps});
    this.loadTextures();
   }
  }
  entry.refs++;
  return entry.material;
 }

 makeTexture(buffer){
  const header=new DataView(buffer),width=header.getUint32(0,true),height=header.getUint32(4,true),format=header.getUint32(8,true);
  const data=new Uint8Array(buffer,20);let texture;
  if(textureFormats.has(format)&&this.view.renderer.extensions.has('WEBGL_compressed_texture_s3tc')&&width%4===0&&height%4===0){
   const mips=[],blockBytes=format===0x31545844?8:16;
   let offset=0,w=width,h=height;
   for(let i=0;i<header.getUint32(16,true);i++){
    const length=Math.ceil(w/4)*Math.ceil(h/4)*blockBytes;
    mips.push({data:data.subarray(offset,offset+length),width:w,height:h});
    offset+=length;w=Math.max(1,w>>1);h=Math.max(1,h>>1);
   }
   texture=new T.CompressedTexture(mips,width,height,textureFormats.get(format));
   texture.minFilter=mips.length>1?T.LinearMipmapLinearFilter:T.LinearFilter;
   texture.anisotropy=Math.min(4,this.view.renderer.capabilities.getMaxAnisotropy());
  }else{
   texture=new T.DataTexture(decodeDxt(data,width,height,format),width,height);
   texture.generateMipmaps=true;texture.minFilter=T.LinearMipmapLinearFilter;
  }
  texture.magFilter=T.LinearFilter;texture.wrapS=texture.wrapT=T.RepeatWrapping;
  texture.colorSpace=T.SRGBColorSpace;texture.needsUpdate=true;
  return texture;
 }

 applySampler(texture,hash,policy){
  const flags=policy?.materials[hash];
  const s=flags===undefined?T.RepeatWrapping:flags&4?T.MirroredRepeatWrapping:flags&1?T.RepeatWrapping:T.ClampToEdgeWrapping;
  const t=flags===undefined?T.RepeatWrapping:flags&8?T.MirroredRepeatWrapping:flags&2?T.RepeatWrapping:T.ClampToEdgeWrapping;
  if(texture.wrapS===s&&texture.wrapT===t)return;
  texture.wrapS=s;texture.wrapT=t;texture.needsUpdate=true;
 }

 animateTextures(seconds){
  if(!this.gamePreview||!this.motion.ready)return false;
  let running=false;
  for(const entry of this.materials.values()){
   const {hash,layer,baseMap,material}=entry;
   if(!baseMap||!this.view.layerVisible(layer)||layer==='race')continue;
   const fallback=this.motion.waterSurfaces.has(hash)?{step:1,u:.11,v:.045}:null;
   const scroll=this.motion.scrolls[hash]??fallback,sequence=this.motion.sequences[hash];
   if(!scroll&&!sequence)continue;
   running||=Boolean(sequence||scroll?.u||scroll?.v);
   let selected=baseMap;
   if(sequence){
    const index=(Math.floor(seconds*sequence.fps)+(sequence.phase??0))%sequence.frames.length;
    const frame=sequence.frames[index];
    if(frame!==hash){
     if(!this.animationFrames.has(frame)){
      const entry={texture:null};this.animationFrames.set(frame,entry);
      this.read('mwTexture',frame).then(buffer=>{
       if(buffer&&this.animationFrames.get(frame)===entry)entry.texture=this.makeTexture(buffer);
      }).catch(()=>{});
     }
     const texture=this.animationFrames.get(frame)?.texture;
     if(texture)selected=texture;
    }
   }
   if(scroll){
    const elapsed=scroll.snap?Math.floor(seconds/scroll.step):seconds;
    if(selected!==baseMap){
     entry.uvMap??=new Map();
     if(!entry.uvMap.has(selected))entry.uvMap.set(selected,selected.clone());
     selected=entry.uvMap.get(selected);
    }
    selected.repeat.set(scroll.repeatU??1,scroll.repeatV??1);
    selected.offset.set((scroll.offsetU??0)+(elapsed*scroll.u)%1,(scroll.offsetV??0)+(elapsed*scroll.v)%1);
   }
   this.applySampler(selected,hash,this.policy);
   material.map=selected;
  }
  return running;
 }

 resetTextureMotion(){
  for(const {baseMap,material} of this.materials.values()){
   if(!baseMap)continue;
   material.map=baseMap;baseMap.offset.set(0,0);baseMap.repeat.set(1,1);
  }
 }

 retainTexture(entry,hash,linear=false){
  if(!hash)return Promise.resolve(null);
  const key=linear?'linear:'+hash:hash;
  let pooled=this.texturePool.get(key);
  if(!pooled){
   pooled={refs:0,promise:this.read('mwTexture',hash).then(buffer=>{
    if(!buffer)return null;
    const texture=this.makeTexture(buffer);
    if(linear){
     texture.colorSpace=T.NoColorSpace;
     texture.wrapS=texture.wrapT=T.ClampToEdgeWrapping;
    }
    return {alpha:new DataView(buffer).getUint32(12,true),texture};
   })};
   this.texturePool.set(key,pooled);
  }
  pooled.refs++;
  (entry.pooled??=[]).push([key,pooled]);
  return pooled.promise;
 }

 loadTextures(){
  while(this.activeTextures<6&&this.requests.length){
   const {key,entry,hash,layer,opacity,maps}=this.requests.shift();
   if(this.materials.get(key)!==entry)continue;
   this.activeTextures++;
   Promise.all([this.retainTexture(entry,hash),...(maps?.hashes??[]).map((id,i)=>this.retainTexture(entry,id,i===2))])
    .then(([result,...extra])=>{
     if(!result||this.materials.get(key)!==entry)return;
     const {alpha,texture}=result;
     const material=entry.material;
     entry.baseMap=material.map=texture;
     material.visible=true;
     this.applySampler(texture,hash,this.gamePreview?this.policy:null);
     material.color.setHex(layer==='shadows'?0x6b6b6b:0xffffff);
     const hprSolid=this.session.hpr&&['terrain','roads','backdrop'].includes(layer);
     if(!hprSolid){
      if(opacity===2||!opacity&&(alpha===1||layer==='plants'&&alpha<2))material.alphaTest=.42;
      if((opacity===3||!opacity&&alpha>=2||layer==='water'||layer==='shadows')&&
         !(layer==='backdrop'&&this.session.mw2012)){
       material.transparent=true;material.depthWrite=false;
       if(layer==='water')material.opacity=.87;
      }
      if(!opacity&&alpha===3){material.blending=T.AdditiveBlending;entry.additive.value=1;}
     }
     if(maps)applyCriterionMaps(material,maps,extra.map(value=>value?.texture));
     if(layer==='shadows'){material.polygonOffset=true;material.polygonOffsetFactor=-1;material.polygonOffsetUnits=-1;}
     material.needsUpdate=true;
     this.refreshClassifiedMaterials(material);
     this.view.invalidate();
    })
    .catch(error=>{if(error.name!=='AbortError')console.warn('Rockport texture',hash,error.message);})
    .finally(()=>{this.activeTextures--;this.loadTextures();});
  }
 }

 applyLayers(){
  const policy=this.gamePreview?this.policy:null;
  for(const page of this.groups.values())if(page.root.visible||!policy)this.applyPageLayers(page,policy);
 }
 applyBackdropSides(){
  for(const entry of this.meshes.values())
   if(entry.backdropDraws?.length&&!entry.backdropOnly)this.updateMesh(entry);
  this.applyLayers();
 }
 refreshClassifiedMaterials(source){
  for(const material of source.zlClassifiedCopies??[]){
   const layer=material.userData.classificationLayer;
   material.copy(source);material.userData.classificationLayer=layer;
   material.onBeforeCompile=source.onBeforeCompile;
   material.customProgramCacheKey=source.customProgramCacheKey.bind(source);
   material.visible=this.view.layerVisible(layer);material.needsUpdate=true;
  }
 }
 applyPageLayers(page,policy){
  for(const mesh of page.root.children){
   const classified=this.meshes.get(mesh.userData.key);
   for(const material of classified?.classificationMaterials??[])material.visible=this.view.layerVisible(material.userData.classificationLayer);
   mesh.visible=this.meshVisible(mesh);
   const entry=this.meshes.get(mesh.userData.key);
   let side=entry?.defaultSide;
   if(entry?.draws){
    const flags=policy?.materials[mesh.userData.hash];
    const sideFlags=this.session.worldPort?this.materialFlags?.[mesh.userData.hash]:flags;
    if(entry.baseMap)this.applySampler(entry.baseMap,mesh.userData.hash,policy);
    if(flags!==undefined&&(flags&32)&&!this.view.nightLighting)mesh.visible=false;
    if(entry.bridge&&entry.material.blending===T.AdditiveBlending){
     entry.material.opacity=policy?0.32:1;
    }
    side=entry.frontOnly?T.FrontSide:sideFlags!==undefined?((sideFlags&16)?T.DoubleSide:T.FrontSide):
     (this.session.worldPort&&!entry.material.transparent?T.FrontSide:T.DoubleSide);
    this.applyDraws(page.id,entry,policy);
   }
   if(entry){
    const previewSide=this.view.backdropReverse?T.BackSide:T.FrontSide;
    for(const material of [entry.material,...(entry.classificationMaterials??[])]){
     const desired=this.view.backdropCull&&(entry.backdropOnly||material.zlBackdropFace)?previewSide:side;
     if(desired!==undefined&&material.side!==desired){material.side=desired;material.needsUpdate=true;}
    }
   }
  }
 }
 applyDraws(id,entry,policy){
  const {mesh,draws}=entry;
  const backdrop=this.view.layerVisible('backdrop'),roof=this.view.layerVisible('tunnelRoof');
  const states=draws.map(draw=>(backdrop||!draw.backdrop)&&(roof||!draw.roof)&&(!policy||policy.drawVisible(id,draw)));
  if(states.every(Boolean)){this.resetDraws(entry);return;}
  if(!states.some(Boolean)){mesh.visible=false;this.resetDraws(entry);return;}
  const signature=states.map(state=>state?'1':'0').join('');
  if(entry.previewMask===signature)return;
  this.resetDraws(entry);
  const original=mesh.geometry,geometry=new T.BufferGeometry();
  for(const [name,attribute] of Object.entries(original.attributes))geometry.setAttribute(name,attribute);
  const visible=draws.filter((_,i)=>states[i]);
  if(!entry.faceMap&&!Array.isArray(mesh.material)){
   const source=original.index.array;
   const indices=new Uint16Array(visible.reduce((total,draw)=>total+draw.size,0));
   const faceMap=new Uint32Array(indices.length/3);
   let offset=0;
   for(const draw of visible){
    indices.set(source.subarray(draw.batchStart,draw.batchStart+draw.size),offset);
    for(let i=0;i<draw.size/3;i++)faceMap[offset/3+i]=draw.batchStart/3+i;
    offset+=draw.size;
   }
   geometry.setIndex(new T.BufferAttribute(indices,1));
   entry.previewFaceMap=faceMap;
  }else{
   const indices=[],faceMap=[],mask=new Uint8Array(entry.original.index.count/3);
   for(const draw of visible)mask.fill(1,draw.batchStart/3,(draw.batchStart+draw.size)/3);
   const groups=original.groups.length?original.groups:[{start:0,count:original.index?.count??original.attributes.position.count,materialIndex:0}];
   for(const group of groups){
    const start=indices.length;
    for(let i=group.start;i<group.start+group.count;i+=3){
     if(mask[entry.faceMap?.[i/3]??i/3]){
      for(let j=0;j<3;j++)indices.push(original.index?.getX(i+j)??i+j);
      faceMap.push(entry.faceMap?.[i/3]??i/3);
     }
    }
    if(indices.length>start)geometry.addGroup(start,indices.length-start,group.materialIndex);
   }
   geometry.setIndex(indices);
   entry.previewFaceMap=faceMap;
  }
  geometry.boundingBox=original.boundingBox;geometry.boundingSphere=original.boundingSphere;
  entry.previewBase=original;entry.previewMask=signature;mesh.geometry=geometry;
 }
 resetDraws(entry){
  if(!entry.previewBase)return;
  for(const name of Object.keys(entry.mesh.geometry.attributes))entry.mesh.geometry.deleteAttribute(name);
  entry.mesh.geometry.dispose();entry.mesh.geometry=entry.previewBase;
  entry.previewBase=null;entry.previewMask=null;
  entry.previewFaceMap=null;
 }
 meshVisible(mesh){
  if(this.root?.visible===false)return false;
  const {layer,key,detailSection}=mesh.userData;
  if(detailSection>=0&&this.wanted.has(detailSection)&&this.groups.get(detailSection)?.ready)return false;
  const raceWall=layer==='race'||(layer==='props'&&this.raceWallTextures?.has(mesh.userData.hash));
  const displayLayer=raceWall?'barrierWalls':layer==='roadMarkings'?'roads':layer;
  const entry=this.meshes.get(key);
  const visible=entry?.classificationMaterials?.length?entry.classificationMaterials.some(material=>material.visible):this.view.layerVisible(displayLayer);
  return visible&&(!this.tunnelRoofs?.has(key)||this.view.layerVisible('tunnelRoof'))&&
   (!this.view.rockport.gamePreview||!raceWall);
 }

 setEdits(world,placement=null){
  this.world=world;
  const omit=Boolean(this.session?.united&&(placement??world).omitSanJuan);
  if(omit!==this.omitSanJuan){
   this.omitSanJuan=omit;
   this.view.nativeContacts.invalidateSources();this.schedule();
  }
  this.tunnelRoofs=new Set(world.tunnelRoofs??[]);
  this.patches=Map.groupBy(world.meshPatches??[],p=>p.key);
  for(const entry of this.meshes.values())this.updateMesh(entry);
 }
 previewMeshTransforms(parts,matrix){
  const current=Map.groupBy(parts,p=>p.key);
  for(const key of new Set([...(this.previewKeys??[]),...current.keys()])){
   const entry=this.meshes.get(key);
   if(!entry)continue;
   const original=this.patches.get(key),items=current.get(key);
   if(items)this.patches.set(key,[...(original??[]),...items.map(p=>({key,faces:p.faces,matrix:matrix.toArray()}))]);
   try{this.updateMesh(entry);}
   finally{if(original)this.patches.set(key,original);else this.patches.delete(key);}
  }
  this.previewKeys=[...current.keys()];
  if(parts.length)this.view.invalidate();
 }

 attach(key,mesh){
  if(Array.isArray(mesh.material))return;
  mesh.userData.key=key;
  this.meshes.set(key,{mesh,original:mesh.geometry,material:mesh.material,faceMap:null,patches:null,external:true});
 }

 detachPlaced(){
  for(const [id,entry] of this.meshes)if(entry.external){
   if(entry.mesh.geometry!==entry.original)entry.mesh.geometry.dispose();
   entry.mesh.geometry=entry.original;
   this.meshes.delete(id);
  }
 }

 updateMesh(entry){
  const {mesh,original}=entry;
  const patches=this.patches.get(mesh.userData.key);
  const rules=this.world?.modelClassifications??[];
  const typed=entry.modelRuns?.some(run=>classificationLayerForRun(rules,this.classificationGame,run,mesh.userData.layer)!==mesh.userData.layer);
  const splitBackdrop=Boolean(this.view.backdropCull&&!entry.backdropOnly&&entry.backdropDraws?.length);
  if(entry.modelNamesSource!==entry.modelRuns){entry.modelNamesSource=entry.modelRuns;entry.modelNames=[...new Set(entry.modelRuns?.map(run=>run.Name)??[])];}
  const signature=JSON.stringify([patches??null,typed?(entry.modelNames??[]).map(name=>[name,classificationFor(rules,this.classificationGame,name)]):null,splitBackdrop]);
  if(signature===entry.patches)return;
  this.resetDraws(entry);
  if(mesh.geometry!==original)mesh.geometry.dispose();
  for(const material of entry.classificationMaterials??[]){material.zlSourceMaterial?.zlClassifiedCopies?.delete(material);material.dispose();}
  entry.classificationMaterials=null;
  if(patches||typed||splitBackdrop){
   const localSpace=entry.external||this.placementId;
   if(localSpace)mesh.updateWorldMatrix(true,false);
   const {result,faceMap,assignments}=patches?patchGeometry(original,patches,localSpace?mesh.matrixWorld:null):
    {result:original.clone(),faceMap:null,assignments:[]};
   result.clearGroups();
   mesh.geometry=result;entry.faceMap=faceMap;
   if(typed||splitBackdrop){
    const materials=[],slots=new Map();let runIndex=0;
    const runs=typed?[...entry.modelRuns].sort((a,b)=>a.FirstFace-b.FirstFace):[];
    const backdropDraws=splitBackdrop?entry.backdropDraws:[];
    const append=(first,count,run,texture=null,source=first)=>{
     if(!count)return;
     const draw=backdropDraws.find(draw=>draw.batchStart+draw.size>source*3);
     const backdrop=Boolean(draw&&draw.batchStart<=source*3);
     const boundary=draw?(backdrop?draw.batchStart+draw.size:draw.batchStart)/3:Infinity;
     const span=Math.min(count,boundary-source);
     const layer=classificationLayerForRun(rules,this.classificationGame,run,mesh.userData.layer),key=layer+':'+(texture??'')+':'+backdrop;
     if(!slots.has(key)){
      const material=texture?surfaceMaterial(this.world,{materials:{road:{texture,rotation:0}}},'road'):entry.material.clone();
      if(!texture){
       material.zlSourceMaterial=entry.material;(entry.material.zlClassifiedCopies??=new Set()).add(material);
       material.onBeforeCompile=entry.material.onBeforeCompile;
       material.customProgramCacheKey=entry.material.customProgramCacheKey.bind(entry.material);
      }
      material.zlBackdropFace=backdrop;
      material.userData={...material.userData,classificationLayer:layer};material.visible=this.view.layerVisible(layer);
      slots.set(key,materials.length);materials.push(material);
     }
     const slot=slots.get(key),last=result.groups.at(-1);
     if(last?.materialIndex===slot&&last.start+last.count===first*3)last.count+=span*3;
     else result.addGroup(first*3,span*3,slot);
     return span;
    };
    if(!patches){
     const appendRange=(first,count,run)=>{
      const end=first+count;
      while(first<end)first+=append(first,end-first,run);
     };
     let end=0;
     for(const run of runs){if(run.FirstFace>end)appendRange(end,run.FirstFace-end,null);appendRange(run.FirstFace,run.Faces,run);end=run.FirstFace+run.Faces;}
     const count=(original.index?.count??original.attributes.position.count)/3;
     if(end<count)appendRange(end,count-end,null);
    }else for(let face=0;face<faceMap.length;face++){
     const source=faceMap[face];while(runIndex+1<runs.length&&runs[runIndex+1].FirstFace<=source)runIndex++;
     const run=runs[runIndex];append(face,1,run&&source>=run.FirstFace&&source<run.FirstFace+run.Faces?run:null,assignments[face],source);
    }
    mesh.material=materials;entry.classificationMaterials=materials;
   }else if(assignments.some(Boolean)){
    const materials=[entry.material],indices=new Map([[null,0]]);
    let start=0;
    while(start<assignments.length){
     const texture=assignments[start];
     if(!indices.has(texture)){
      indices.set(texture,materials.length);
      materials.push(surfaceMaterial(this.world,{materials:{road:{texture,rotation:0}}},'road'));
     }
     let end=start+1;while(end<assignments.length&&assignments[end]===texture)end++;
     result.addGroup(start*3,(end-start)*3,indices.get(texture));start=end;
    }
    mesh.material=materials;
   }else mesh.material=entry.material;
  } else {mesh.geometry=original;entry.faceMap=null;mesh.material=entry.material;}
  entry.patches=signature;
 }

 pickPass(mesh){
  return mesh.parent?.parent===this.view.backgroundScene?0:1;
 }
 pickIntersection(raycast,members=null,accept=null,includeMesh=null){
  if(!this.root.visible)return null;
  const visible=[];
  for(const {mesh,external} of this.meshes.values())
   if(!external&&this.selectable(mesh,members)&&(!includeMesh||includeMesh(mesh)))visible.push(mesh);
  const hits=raycast.intersectObjects(visible,false);
  let best=null,bestPass=-1;
  for(const hit of hits){
   if((Array.isArray(hit.object.material)?hit.object.material[hit.face.materialIndex]:hit.object.material)?.visible===false)continue;
   if(accept&&!accept(hit))continue;
   const pass=this.pickPass(hit.object);
   if(pass===1)return hit;
   if(pass>bestPass){best=hit;bestPass=pass;}
  }
  return best;
 }
 selectable(mesh,members){
  return mesh.visible&&(Array.isArray(mesh.material)||mesh.material.visible)&&mesh.parent?.visible&&
   mesh.userData.layer!=='roadMarkings'&&(mesh.userData.layer!=='backdrop'||this.view.layerVisible('backdrop'))&&
   (!this.linked||mesh.userData.layer!=='shadows')&&(!members||members.has(mesh.userData.key));
 }
 selectBox(projection,mode,members){
  if(!this.root.visible)return [];
  const selected=[];
  for(const entry of this.meshes.values()){
   const {mesh}=entry;
   if(entry.external&&!members&&mode==='draw'||!this.selectable(mesh,members))continue;
   let visible=true;
   for(let parent=mesh.parent;parent;parent=parent.parent)if(!parent.visible){visible=false;break;}
   if(!visible)continue;
   const individual=mode!=='face'&&entry.modelRuns?.some(run=>
    classificationLayerForRun(this.world?.modelClassifications,this.classificationGame,run,mesh.userData.layer)==='props');
   const source=entry.previewFaceMap??entry.faceMap;
   const hits=facesInFrustum(mesh,projection,{firstOnly:mode==='draw'&&!individual,contained:mode==='face',faceMap:source});
   if(!hits.length)continue;
   const seeds=new Set(hits.map(i=>source?.[i]??i));
   if(mode==='model'){
    const instances=new Set();
    for(const face of seeds){
     const run=entry.modelRuns?.find(run=>face>=run.FirstFace&&face<run.FirstFace+run.Faces);
     if(!run||instances.has(run.Instance))continue;instances.add(run.Instance);
     const model=singleModelSelection(this,entry,face,members);if(model)selected.push(...(model.kind==='multi'?model.items:[model]));
    }
    continue;
   }
   if(individual){
    const layerOf=run=>classificationLayerForRun(this.world?.modelClassifications,this.classificationGame,run,mesh.userData.layer);
    const groups=new Map(entry.modelRuns.filter(run=>this.view.layerVisible(layerOf(run))&&[...seeds].some(face=>face>=run.FirstFace&&face<run.FirstFace+run.Faces))
     .map(run=>[run.Instance+':'+layerOf(run),{instance:run.Instance,layer:layerOf(run)}]));
    for(const {instance,layer} of groups.values()){
     const faces=entry.modelRuns.filter(run=>run.Instance===instance&&layerOf(run)===layer).flatMap(run=>Array.from({length:run.Faces},(_,i)=>run.FirstFace+i));
     selected.push({kind:'meshPart',key:mesh.userData.key,layer:mesh.userData.layer,faces,instance});
    }
    continue;
   }
   let faces=mode==='draw'?null:mode==='face'?[...seeds]:connectedFaces(entry.original,seeds);
   if(mode==='connected'&&source){
    const available=new Set(source);
    faces=faces.filter(face=>available.has(face));
   }
   const {key,layer}=mesh.userData;
   selected.push({kind:'meshPart',key,layer,faces});
  }
  return selected;
 }

 pickHit(hit,mode,members=null){
  const mesh=hit.object,key=mesh.userData.key;
  const entry=this.meshes.get(key),face=(entry.previewFaceMap??entry.faceMap)?.[hit.faceIndex]??hit.faceIndex;
  if(mode==='model'){
   const selection=singleModelSelection(this,entry,face,members);
   if(!selection&&entry.selectionError&&this.view)this.view.selectionError=entry.selectionError;
   return selection;
  }
  let faces=mode==='face'?[face]:mode==='connected'?connectedFaces(entry.original,face):null;
  const run=entry.modelRuns?.find(run=>face>=run.FirstFace&&face<run.FirstFace+run.Faces);
  const layer=classificationLayerForRun(this.world?.modelClassifications,this.classificationGame,run,mesh.userData.layer);
  if(run&&(mode==='draw'||layer==='props')){
   faces=entry.modelRuns.filter(part=>part.Instance===run.Instance&&
    classificationLayerForRun(this.world?.modelClassifications,this.classificationGame,part,mesh.userData.layer)===layer)
    .flatMap(part=>Array.from({length:part.Faces},(_,i)=>part.FirstFace+i));
  }
  const source=entry.previewFaceMap??entry.faceMap;
  if(mode==='connected'&&source){
   const available=new Set(source);
   faces=faces.filter(i=>available.has(i));
  }
  return {kind:'meshPart',key,faces,instance:run?.Instance,position:hit.point.toArray(),layer:mesh.userData.layer};
 }

 edgesFor(item){
  const entry=this.meshes.get(item.key);
  if(!entry)return [];
  const render=entry.mesh.geometry,index=render.index,p=render.attributes.position;
  const chosen=item.faces&&new Set(item.faces),count=(index?index.count:p.count)/3;
  const result=[];
  for(let face=0;face<count;face++){
   if(chosen&&!chosen.has((entry.previewFaceMap??entry.faceMap)?.[face]??face))continue;
   const triangle=[];
   const point=new T.Vector3();
   for(let k=0;k<3;k++){
    const at=index?index.getX(face*3+k):face*3+k;
    triangle.push(point.fromBufferAttribute(p,at).applyMatrix4(entry.mesh.matrixWorld).toArray());
   }
   result.push(...triangle);
  }
  return result;
 }

 roadTextures(slot,query=''){
  if(!this.session)return [];
  const categories=slot.startsWith('walk')||slot.startsWith('side')?/SIDEWALK|PAVE|CONCRE|CURB|KERB|GRAVEL/:
   ['wall','wallL','wallR','bridge','bridgePillar','tunnel','median'].includes(slot)?/WALL|BARRIER|CONCRE|FENCE|BRICK|PILLAR|MEDIAN|RAIL|ROADCENTER/:
   /(^RDP_)|ROAD|ASPHALT|ZEBRA|STRIP/;
  const search=query.trim().toUpperCase(),choices=new Map();
  const include=(hash,name)=>{
   if(hash>0&&Number.isInteger(hash))choices.set(hash,{hash,name:name||'NFS '+hash.toString(16).padStart(8,'0').toUpperCase()});
  };
  const names=this.session.textureNames??{};
  for(const [key,name] of Object.entries(names)){
   const hash=Number(key),upper=name.toUpperCase();
   if(search?upper.includes(search)||hash.toString(16).toUpperCase().includes(search):categories.test(upper))include(hash,name);
  }
  for(const {mesh,external} of this.meshes.values()){
   const {hash,layer}=mesh.userData;
   if(external||!hash||!['roads','terrain','barrierWalls','tunnelRoof'].includes(layer))continue;
   if(!search||names[hash]?.toUpperCase().includes(search)||hash.toString(16).toUpperCase().includes(search))include(hash,names[hash]);
  }
  return [...choices.values()].sort((a,b)=>a.name.localeCompare(b.name)||a.hash-b.hash);
 }

 async sampleTexture(key){
  const entry=this.meshes.get(key),hash=entry?.mesh.userData.hash;
  if(entry?.external){
   const image=entry.material.map?.image;
   if(!(image instanceof HTMLImageElement||image instanceof HTMLCanvasElement||image instanceof ImageBitmap))return null;
   const canvas=document.createElement('canvas');canvas.width=image.width;canvas.height=image.height;
   canvas.getContext('2d').drawImage(image,0,0);
   return {data:canvas.toDataURL(),native:!entry.material.map.flipY,name:'配置モデルのテクスチャ'};
  }
  return hash?this.sampleGameTexture(hash):null;
 }

 texturePeriodsAt(key,face){
  const entry=this.meshes.get(key);
  return entry?meshTexturePeriods(entry.original,entry.mesh.matrixWorld,face):null;
 }

 roadTexturePeriods(hash,near){
  const focus=new T.Vector3(...near),sample=new T.Vector3();
  let best=Infinity,result=null;
  for(const entry of this.meshes.values()){
   if(entry.external||entry.mesh.userData.hash!==hash)continue;
   const geometry=entry.original,{position}=geometry.attributes,index=geometry.index;
   const matrix=entry.mesh.matrixWorld,count=Math.floor((index?.count??position.count)/3);
   for(let face=0,step=Math.max(1,Math.floor(count/64));face<count;face+=step){
    sample.fromBufferAttribute(position,index?index.getX(face*3):face*3).applyMatrix4(matrix);
    const distance=sample.distanceToSquared(focus);
    if(distance>=best)continue;
    const periods=meshTexturePeriods(geometry,matrix,face);
    if(periods){best=distance;result=periods;}
   }
  }
  // World United region 1857 uses this repeat on the RDP road-lane texture.
  return result??(this.session?.united&&hash===0x28CD68E6?{tileAcross:4.1,tileAlong:32}:null);
 }

 async sampleGameTexture(hash){
  const buffer=await this.read('mwTexture',hash);
  if(!buffer)return null;
  const header=new DataView(buffer),width=header.getUint32(0,true),height=header.getUint32(4,true),format=header.getUint32(8,true);
  const canvas=document.createElement('canvas');canvas.width=width;canvas.height=height;
  const data=decodeDxt(new Uint8Array(buffer,20),width,height,format);
  canvas.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(data.buffer),width,height),0,0);
  return {data:canvas.toDataURL(),native:true,hash,name:this.session?.textureNames?.[hash]||'NFS '+hash.toString(16).padStart(8,'0').toUpperCase()};
 }

 surfaces(){
  const active=[...this.wanted].map(id=>this.groups.get(id)).filter(Boolean);
  if(this.session?.world||this.session?.ug2||this.session?.undercover||this.session?.carbon)return active.flatMap(page=>page.ground?[page.ground]:[]);
  return active.flatMap(page=>page.root.children.filter(mesh=>
   mesh.userData.layer==='roads'||mesh.userData.layer==='terrain'));
 }

 remove(id){
  const page=this.groups.get(id);
  if(!page)return;
  page.ground?.geometry.dispose();
  page.root.removeFromParent();
  for(const mesh of page.root.children){
   const entry=this.meshes.get(mesh.userData.key);
   if(entry)this.resetDraws(entry);
   for(const material of entry?.classificationMaterials??[]){material.zlSourceMaterial?.zlClassifiedCopies?.delete(material);material.dispose();}
   if(entry&&entry.original!==mesh.geometry)entry.original.dispose();
   this.meshes.delete(mesh.userData.key);
   mesh.geometry.dispose();
  }
  for(const key of page.materials){
   const entry=this.materials.get(key);
   if(--entry.refs===0){
    for(const texture of entry.uvMap?.values()??[])texture.dispose();
    for(const [poolKey,pooled] of entry.pooled??[])if(--pooled.refs===0){
     this.texturePool.delete(poolKey);
     pooled.promise.then(result=>result?.texture.dispose()).catch(()=>{});
    }
    entry.material.dispose();
    this.materials.delete(key);
   }
  }
  this.groups.delete(id);
  this.view.invalidate();
 }
}
