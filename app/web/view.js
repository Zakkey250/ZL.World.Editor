import * as T from 'three';
import {omitSanJuanRoutes} from './san-juan.js';
import {CARP,pathsFor,renderCarp,TrafficPreview,nodeAt,edgeAt,draftEdge} from './carp.js';
import {patchMesh,patchOutline} from './terrain.js';
import {streetGrid} from './road-layout.js';
import {GLTFLoader} from './vendor/addons/loaders/GLTFLoader.js';
import {GLTFExporter} from './vendor/addons/exporters/GLTFExporter.js';
import {decodePage} from './page.js';
import {asset,assetMesh,assetMaterial} from './assets.js';
import {coast,terrainAt,brushDistance,controls,cubic,roadPosition,distance,footprints,catalog,profiles} from './model.js';
import {RockportView} from './rockport.js';
import {roadMesh as renderRoadMesh} from './road-mesh.js';
import {TerrainCut} from './terrain-cut.js';
import {contactMesh,placedContacts,roadContactMaterial} from './contacts.js';
import {NativeContacts} from './native-contacts.js';
import {roadNetwork,rowDimensions,nativeProfileRoads} from './road-layout.js';
import {junctionMesh} from './junction-mesh.js';
import {buildFrsMeshes,frsStreetGrid} from './frs-road-builder.js';
import {finishFor,surfaceMaterial,remapUV,setTextureRedraw} from './materials.js';
import {classificationFor,objectDefaultLayer} from './object-types.js';
import {LayerBlink} from './layer-blink.js';
export function roadMesh(world,road,ghost=false){
 const roads=nativeProfileRoads([road]);
 const built=ghost&&roads.length?buildFrsMeshes({...world,roads},null,true):null;
 return built?.roads.get(road.id)??renderRoadMesh(world,road,ghost);
}

const colorMaterial = new T.MeshStandardMaterial({vertexColors:true,side:T.DoubleSide,roughness:.96});
const vec=p=>new T.Vector3(...p);
function pathLine(points,color,opacity=1){
 const geom=new T.BufferGeometry().setFromPoints(points.map(vec));
 return new T.Line(geom,new T.LineBasicMaterial({color,transparent:opacity<1,opacity,depthTest:false}));
}
const emptyCarpWorld={paths:[],nativeEdits:{},carpDrafts:[]};
const upNormal=new T.Vector3();
const walkable=hit=>hit.face&&Math.abs(upNormal.copy(hit.face.normal).transformDirection(hit.object.matrixWorld).y)>.4;
function release(group){
 group.traverse(o=>{
  if(o.isInstancedMesh)o.dispose();
  if(!o.userData.shared && o.geometry)o.geometry.dispose();
  if(o.userData.ownMaterial)o.material?.dispose();
 });group.clear();
}
function nativeRoadMeshes(world,ground,exportContacts=false){
 const roads=nativeProfileRoads(world.roads);
 return roads.length?buildFrsMeshes({...world,roads},null,false,ground,exportContacts):null;
}
function roadModels(world,network,ground,ids=null,frs=nativeRoadMeshes(world,ground),models=null){
 const segments=world.roads.filter(r=>!ids||ids.has(r.id)).map(r=>
  frs?.roads.get(r.id)??renderRoadMesh(world,r,false,network.rows.get(r.id),ground,models));
 const joints=network.joints.filter(j=>!ids||j.arms.some(arm=>ids.has(arm.run.road.id))).flatMap(j=>{
  const generated=frs?.joints.get(j.id);
  return generated?[generated]:frs?.claimedJoints.has(j.id)?[]:[junctionMesh(world,j)];
 });
 if(ids&&frs){
  for(const [id,root] of frs.roads)if(!ids.has(id))release(root);
  for(const root of frs.joints.values())if(!joints.includes(root))release(root);
 }
 return [...segments,...joints];
}
function noise(x,z){const v=Math.sin(x*127.1+z*311.7)*43758.5453;return v-Math.floor(v);}
function groundTexture(){
 const c=document.createElement('canvas');c.width=c.height=256;const ctx=c.getContext('2d'),im=ctx.createImageData(256,256);
 for(let j=0;j<256;j++)for(let i=0;i<256;i++){
  const v=206+noise(i,j)*46+6*Math.sin(i*.08)*Math.sin(j*.13);
  const k=(j*256+i)*4;im.data[k]=im.data[k+1]=im.data[k+2]=v;im.data[k+3]=255;
 }
 ctx.putImageData(im,0,0);const tex=new T.CanvasTexture(c);tex.wrapS=tex.wrapT=T.RepeatWrapping;tex.colorSpace=T.SRGBColorSpace;tex.anisotropy=4;return tex;
}
const paints={grass:'#82965d',earth:'#b19a77',rock:'#9ba09b'};
export class View {
 constructor(canvas,onCamera,onWorldProgress,host){
  this.canvas=canvas;this.onCamera=onCamera;
  this.renderer=new T.WebGLRenderer({canvas,antialias:true,powerPreference:'high-performance'});
  this.renderer.setPixelRatio(Math.min(devicePixelRatio,1.65));this.renderer.shadowMap.enabled=true;this.renderer.shadowMap.type=T.PCFSoftShadowMap;
  this.scene=new T.Scene();this.backgroundScene=new T.Scene();this.skyColor=new T.Color('#aebfb9');
  this.terrainCut=new TerrainCut();this.sunsetTint={value:new T.Color(1,1,1)};
  this.renderer.setClearColor(this.skyColor);this.renderer.autoClear=false;
  this.ortho=new T.OrthographicCamera(-1,1,1,-1,.1,60000);
  this.perspective=new T.PerspectiveCamera(52,1,.05,42000);
  this.camera=this.ortho;
  this.focus=new T.Vector3();this.yaw=.44;this.pitch=.9;this.span=190;
  this.light=new T.DirectionalLight('#fff0cc',2.25);this.light.castShadow=true;
  this.light.shadow.mapSize.set(2048,2048);Object.assign(this.light.shadow.camera,{left:-230,right:230,top:230,bottom:-230,far:1250});this.light.shadow.normalBias=.15;
  this.ambient=new T.HemisphereLight('#f2f7fe','#a0a789',1.6);
  this.scene.add(this.ambient,this.light,this.light.target);
  this.base=new T.Group();this.roads=new T.Group();this.items=new T.Group();this.guides=new T.Group();this.overlay=new T.Group();this.network=new T.Group();
  this.scopeGuide=new T.Group();this.scene.add(this.base,this.roads,this.items,this.network,this.guides,this.overlay,this.scopeGuide);this.custom=new Map();this.ray=new T.Raycaster();
  this.assemblyGuides=new Map();
  this.linkedWorlds=new Map();this.linkedSources=new Map();this.host=host;
  this.surfaceRay=new T.Raycaster();this.probeDirection=new T.Vector3(0,-1,0);
  this.groundMat=new T.MeshStandardMaterial({map:groundTexture(),vertexColors:true,roughness:1});this.grid=true;this.pending=false;
  this.hiddenLayers=new Set();
  this.layerBlink=new LayerBlink();
  this.network.userData.layer='carp';this.guides.userData.layer='grid';
  this.onWorldProgress=onWorldProgress;
  this.rockport=new RockportView(this,status=>{if(!this.world?.projectSetup?.replaceBaseVisual)onWorldProgress(status);},host);
  this.nativeContacts=new NativeContacts(this,host);
  this.traffic=new TrafficPreview(this);this.carpOverlay={race:true,traffic:true,lanes:true,xray:false};
  setTextureRedraw(()=>this.invalidate());
  new ResizeObserver(()=>this.cameraUpdate()).observe(canvas);
 }
 invalidate(){
  if(this.pending)return;
  this.pending=true;
  requestAnimationFrame(()=>{
   this.pending=false;this.renderer.clear();const time=performance.now()/1000;
   const elapsed=time-(this.gamePreviewSince??time);
   const moving=this.rockport.motion.tick(elapsed),animated=this.rockport.animateTextures(elapsed);
   const traffic=this.traffic?.tick(time)??false;
   const restoreBlink=this.layerBlink.apply([this.scene,this.backgroundScene],time*1000);
   try{
   if(this.backgroundScene.children.length&&this.layerVisible('backdrop')){
    this.renderer.render(this.backgroundScene,this.camera);this.renderer.clearDepth();
   }
   this.renderer.render(this.scene,this.camera);
   }finally{restoreBlink();}
   if(this.layerBlink.layers.size&&!this.blinkTimer)this.blinkTimer=setTimeout(()=>{this.blinkTimer=null;this.invalidate();},500-(performance.now()%500));
   if(moving||animated||traffic)this.invalidate();
  });
 }
 cameraUpdate(){
  const w=this.canvas.clientWidth,h=this.canvas.clientHeight;if(!w||!h)return;
  if(this.width!==w||this.height!==h){this.renderer.setSize(w,h,false);this.width=w;this.height=h;}
  const a=w/h;
  const perspective=this.camera===this.perspective;
  if(perspective)this.camera.aspect=a;
  else Object.assign(this.camera,{left:-this.span*a/2,right:this.span*a/2,top:this.span/2,bottom:-this.span/2});
  this.camera.updateProjectionMatrix();
  const baseRadius=perspective?this.span/(2*Math.tan(T.MathUtils.degToRad(this.perspective.fov/2))):Math.max(300,this.span*1.6);
  // Back up the orthographic eye along its view axis without shifting the frame or the movement limit.
  const radius=perspective||this.rockport.gamePreview?baseRadius:Math.max(2400,baseRadius);
  this.focus.y=Math.max(this.focus.y,-100-Math.sin(this.pitch)*baseRadius);
  this.orbitRadius=radius;this.updateFog();
  this.camera.position.set(Math.sin(this.yaw)*Math.cos(this.pitch),Math.sin(this.pitch),Math.cos(this.yaw)*Math.cos(this.pitch)).multiplyScalar(radius).add(this.focus);
  this.camera.lookAt(this.focus);this.camera.updateMatrixWorld();
  this.positionLight();this.terrainCut.focus(this.focus);
  this.onCamera?.();this.rockport.schedule();this.invalidate();
  this.nativeContacts.schedule();
  for(const linked of this.linkedWorlds.values())if(linked.root.visible)linked.schedule();
 }
 positionLight(){
  this.light.position.copy(this.focus).add(this.sunDirection??new T.Vector3(-185,300,-105));
  this.light.target.position.copy(this.focus);
 }
 lighting(profile,time){
  this.nightLighting=time>.65||time<.24;
  this.sunDirection=null;this.sunsetTint.value.setRGB(1,1,1);this.scene.fog=null;this.backgroundScene.fog=null;this.sunsetFog=null;
  this.light.color.set('#fff0cc');this.light.intensity=2.25;
  this.ambient.color.set('#f2f7fe');this.ambient.intensity=1.6;
  this.skyColor.set('#aebfb9');
  if(profile?.weather.length){
   const frames=profile.weather,k=frames.findIndex(w=>w.time>=time);
   const a=k<=0?frames.at(-1):frames[k-1],b=frames[k<0?0:k];
   const wrap=b.time<a.time,t0=wrap&&time<b.time+1&&time<a.time?time+1:time;
   const t=T.MathUtils.clamp((t0-a.time)/Math.max(.001,b.time-a.time+(wrap?1:0)),0,1);
   const scalar=key=>T.MathUtils.lerp(a[key],b[key],t);
   const color=key=>new T.Color().fromArray(a[key]).lerp(new T.Color().fromArray(b[key]),t);
   const direct=color('diffuse'),ambient=color('ambient'),fog=color('fog');
   this.light.color.copy(direct);this.light.intensity=Math.max(0,scalar('sunPower'));
   this.ambient.color.copy(ambient);this.ambient.intensity=Math.max(0,scalar('ambientPower'));
   this.skyColor.copy(fog);
   const near=Math.max(0,scalar('fogStart')),far=Math.max(near+1,scalar('fogEnd'));
   this.sunsetFog={near,far};this.scene.fog=new T.Fog(fog);this.backgroundScene.fog=this.scene.fog;this.updateFog();
   const angle=time*2*Math.PI+profile.azimuth*Math.PI/180;
   this.sunDirection=new T.Vector3(Math.cos(angle)*340,Math.max(.16,-Math.cos(time*2*Math.PI))*350,Math.sin(angle)*340);
   this.sunsetTint.value.copy(ambient).multiplyScalar(scalar('ambientPower')*.44).add(direct.multiplyScalar(scalar('sunPower')*.21));
   const tint=this.sunsetTint.value,clamp=v=>T.MathUtils.clamp(v,.13,1.55);
   tint.setRGB(clamp(tint.r),clamp(tint.g),clamp(tint.b));
  }
  this.renderer.setClearColor(this.skyColor);this.positionLight();this.rockport?.applyLayers();this.invalidate();
 }
 updateFog(){
  if(!this.scene.fog||!this.sunsetFog)return;
  const {near,far}=this.sunsetFog;
  const orbit=this.camera===this.ortho?(this.orbitRadius??0):0;
  this.scene.fog.near=orbit+near;this.scene.fog.far=orbit+Math.max(far,this.span*.9);
 }
 pan(dx,dy){
  const k=this.span/this.canvas.clientHeight;this.focus.x+=k*(-dx*Math.cos(this.yaw)-dy*Math.sin(this.yaw)/Math.sin(this.pitch));this.focus.z+=k*(dx*Math.sin(this.yaw)-dy*Math.cos(this.yaw)/Math.sin(this.pitch));this.cameraUpdate();
 }
 fly(x,y,z,turn,dt,fast){
  const move=Math.max(12,Math.min(1200,this.span*.65))*dt*(fast?3:1);
  const length=Math.max(1,Math.hypot(x,z)),sy=Math.sin(this.yaw),cy=Math.cos(this.yaw);
  this.focus.x+=move*(cy*x-sy*z)/length;
  this.focus.z+=move*(-sy*x-cy*z)/length;
  this.focus.y+=move*y;
  this.yaw+=turn*dt*(fast?2.3:1.25);
  this.cameraUpdate();
 }
 zoom(k){this.span=T.MathUtils.clamp(this.span*k,18,24000);this.cameraUpdate();}
 setGamePreview(enabled){
  this.rockport.gamePreview=enabled;
  this.gamePreviewBackdrop=true;
  this.rockport.motion.root.visible=enabled;
  this.gamePreviewSince=performance.now()/1000;
  if(enabled&&this.rockport.session)this.rockport.motion.prepare(this.rockport.session);
  if(enabled)this.rockport.prepareVisibility();
  if(!enabled){this.rockport.motion.lastZone=null;this.rockport.resetTextureMotion();}
  this.applyLayers();this.rockport.schedule();this.invalidate();
 }
 toggleProjection(){
  this.camera=this.camera===this.ortho?this.perspective:this.ortho;
  this.cameraUpdate();
  return this.camera===this.perspective;
 }
 topView(){
  this.camera=this.ortho;
  this.pitch=Math.PI/2;this.yaw=0;this.cameraUpdate();
 }
 openRockport(catalog){
  this.hiddenLayers.clear();
  this.hiddenLayers.add('barrierWalls');this.hiddenLayers.add('assetLibrary');
  if(localStorage.getItem('zl-tunnel-roof')==='false')this.hiddenLayers.add('tunnelRoof');
  if(catalog){this.hiddenLayers.add('carp');if(!catalog.hpr)this.hiddenLayers.add('backdrop');}
  this.rockport.open(catalog);
  this.nativeContacts.open(catalog);
 }
 focusRockport(x,z,span=560,height=null){
  let nearest=null,d=Infinity;
  const consider=p=>{
   const dist=(x-p[0])**2+(z-p[2])**2;
   if(dist<d){d=dist;nearest=p;}
  };
  if(height==null){
   for(const p of this.native?.nodes??[])consider(p);
   if(!nearest)for(const section of this.rockport.session?.sections??[])
    if(section.id>=0&&!section.backdrop&&!section.libraryOnly)consider([section.x,section.y,section.z]);
   const point=new T.Vector3();
   for(const linked of this.linkedWorlds.values()){
    const matrix=linked.root.matrixWorld;
    if(linked.source.routes?.nodes?.length){
     for(const p of linked.source.routes.nodes)consider(point.fromArray(p).applyMatrix4(matrix).toArray());
    }else for(const section of linked.session.sections){
     if(section.id>=0&&!section.backdrop&&!section.libraryOnly)
      consider(point.set(section.x,section.y,section.z).applyMatrix4(matrix).toArray());
    }
   }
  }
  this.focus.set(x,height??nearest?.[1]??0,z);
  this.span=span;
  this.yaw=.34;
  this.pitch=.96;
  this.cameraUpdate();
 }
 layerVisible(layer){return layer==='backdrop'&&this.rockport.gamePreview?this.gamePreviewBackdrop!==false:!this.hiddenLayers.has(layer);}
 layerState(layer){return !this.layerVisible(layer)?'hidden':this.layerBlink.layers.has(layer)?'blink':'visible';}
 cycleLayer(layer){const next={visible:'blink',blink:'hidden',hidden:'visible'}[this.layerState(layer)];this.setLayer(layer,next!=='hidden');this.layerBlink.set(layer,next==='blink');this.invalidate();return next;}
 setLayer(layer,visible){
  this.layerBlink.set(layer,false);
  if(layer==='backdrop'&&this.rockport.gamePreview){this.gamePreviewBackdrop=visible;this.rockport.schedule();this.applyLayers();this.invalidate();return;}
  if(visible)this.hiddenLayers.delete(layer);else this.hiddenLayers.add(layer);
  if((layer==='carpRace'||layer==='carpTraffic')&&this.world)this.drawNetwork();
  this.applyLayers();
  if(layer==='backdrop'||layer==='assetLibrary'||layer==='barrierWalls')this.rockport.schedule();
  this.invalidate();
 }
 applyLayers(){
  for(const group of [this.base,this.items,this.roads])for(const mesh of group.children)
   mesh.visible=this.layerVisible(mesh.userData.layer);
  for(const road of this.roads.children)for(const mesh of road.children)
   if(mesh.userData.layer)mesh.visible=this.layerVisible(mesh.userData.layer);
  for(const [key,entry] of this.rockport.meshes)if(entry.external)
   entry.mesh.visible=this.rockport.meshVisible(entry.mesh);
  for(const item of this.items.children)for(const child of item.children)
   if(child.userData.technical)child.visible=!this.rockport.gamePreview&&child.userData.technical===this.technicalTool&&
    (child.userData.technical!=='carp'||this.layerVisible('carp')&&this.layerVisible('carpRace'));
  this.guides.visible=this.layerVisible('grid')&&!this.rockport.gamePreview;
  this.network.visible=this.layerVisible('carp')&&!this.rockport.gamePreview;
  this.nativeContacts.setActive(this.technicalTool==='contacts'&&!this.rockport.gamePreview);
  this.overlay.visible=this.scopeGuide.visible=!this.rockport.gamePreview;
  this.rockport.applyLayers();
  for(const linked of this.linkedWorlds.values()){
   linked.carpGuide.visible=this.network.visible;
   linked.applyLayers();linked.schedule();
  }
 }

 linkedTransform(linked,item,source){
  this.transform(linked.root,item);
  linked.root.position.sub(new T.Vector3(...(item.pivot??source.pivot)).multiplyScalar(item.scale).applyQuaternion(linked.root.quaternion));
  linked.root.updateMatrix();linked.root.updateMatrixWorld(true);
 }
 disposeLinkedWorld(linked){
  release(linked.carpGuide);
  linked.open(null);linked.decoder.dispose();linked.motion.root.removeFromParent();linked.root.removeFromParent();
 }
 clearWorldPreview(){
  if(!this.worldPreview)return;
  release(this.worldPreview.root);this.worldPreview.root.removeFromParent();this.worldPreview=null;
  this.invalidate();
 }
 previewLinkedWorld(source,p,rotation){
  const pivot=source.placementPivot;
  if(this.worldPreview?.source!==source){
   this.clearWorldPreview();
   const root=new T.Group(),outline=pathLine([...source.outline,source.outline[0]],'#8effe0');
   outline.material.depthWrite=false;outline.userData.ownMaterial=true;outline.renderOrder=23;
   root.add(outline);this.scene.add(root);
   if(source.routes?.edges?.length){
    const coords=[];
    for(const edge of pathsFor(emptyCarpWorld,source.routes)){
     const steps=edge.flags&CARP.curved?8:1;
     for(let i=0;i<steps;i++)for(const t of [i/steps,(i+1)/steps]){
      const [x,,z]=cubic(edge.control,t);coords.push(x,0,z);
     }
    }
    const geometry=new T.BufferGeometry().setAttribute('position',new T.Float32BufferAttribute(coords,3));
    const roads=new T.LineSegments(geometry,new T.LineBasicMaterial({color:'#66ded2',transparent:true,opacity:.65,depthTest:false,depthWrite:false}));
    roads.userData.ownMaterial=true;roads.renderOrder=22;root.add(roads);
   }
   this.worldPreview={root,source};
  }
  this.linkedTransform(this.worldPreview,{p,pivot,rotation,scale:1},source);
  this.worldPreview.root.visible=true;
  this.invalidate();
 }
 worldPreviewOutline(){
  const preview=this.worldPreview;
  return preview?.root.visible?preview.source.outline.map(p=>preview.root.localToWorld(vec(p)).toArray()):null;
 }
 hideWorldPreview(){
  if(this.worldPreview){this.worldPreview.root.visible=false;this.invalidate();}
 }
 meshWorld(key){
  if(!key.startsWith('world:'))return this.rockport;
  return this.linkedWorlds.get(key.split(':',3)[1]);
 }
 meshEntry(key){return this.meshWorld(key)?.meshes.get(key);}
 meshEdges(item){return this.meshWorld(item.key)?.edgesFor(item)??[];}
 sampleMeshTexture(key){return this.meshWorld(key)?.sampleTexture(key)??Promise.resolve(null);}
 syncLinkedWorlds(placements){
  const wanted=new Set(placements.filter(item=>!item.hidden).map(item=>item.id));
  let moved=false;
  for(const [id,linked] of this.linkedWorlds)if(!wanted.has(id)){
   this.disposeLinkedWorld(linked);this.linkedWorlds.delete(id);moved=true;
  }
  for(const item of placements){
   const source=this.linkedSources.get(item.file);
   if(!wanted.has(item.id)||!source)continue;
   let linked=this.linkedWorlds.get(item.id);
   if(!linked){
    linked=new RockportView(this,status=>{if(this.world?.projectSetup?.replaceBaseVisual)this.onWorldProgress(status);},this.host,true);
    linked.placementId=item.id;linked.source=source;
    linked.carpGuide=new T.Group();linked.root.add(linked.carpGuide);
    linked.open(source.catalog);this.linkedWorlds.set(item.id,linked);
    moved=true;
   }
   const prior=linked.root.matrix.clone();
   this.linkedTransform(linked,item,source);
   if(!prior.equals(linked.root.matrix))moved=true;
   linked.setEdits(this.world,item);linked.schedule();
  }
  if(moved)this.nativeContacts.invalidateSources();
 }
 frame(w,native){
  const points=[...Object.values(w.nodes),...w.objects.map(o=>o.p),...(native?.nodes??[]),...w.paths.flat(),
   ...(w.groundPatches??[]).flatMap(p=>patchOutline(p).map(([x,z])=>new T.Vector3(x,p.height,z).applyMatrix4(p.matrix?new T.Matrix4().fromArray(p.matrix):new T.Matrix4()).toArray())),
   ...(this.rockport.session?.sections??[]).filter(s=>s.id>=0).map(s=>[s.x,s.y,s.z])];
  if(w.landscape==='coast'&&!this.linkedWorlds.size){this.focus.set(-15,0,-10);this.span=174;this.yaw=.32;this.pitch=.88;}
  else if(points.length||this.linkedWorlds.size){const box=new T.Box3();for(const p of points)box.expandByPoint(vec(p));
   const transform=new T.Object3D();for(const o of w.objects){const bounds=this.custom.get(o.type)?.userData.bounds;if(bounds){this.transform(transform,o);box.union(bounds.clone().applyMatrix4(transform.matrix));}}
   for(const linked of this.linkedWorlds.values())box.union(linked.source.bounds.clone().applyMatrix4(linked.root.matrixWorld));
   box.getCenter(this.focus);const s=box.getSize(new T.Vector3());this.span=Math.max(70,s.x/(this.canvas.clientWidth/this.canvas.clientHeight)*1.3,s.z*1.15,s.y*1.35);this.yaw=0;this.pitch=1.29;}
  else {this.focus.set(0,0,0);this.span=150;}
  this.cameraUpdate();
 }
 sync(w,native){
  this.world=w;this.native=native;this.land(w,native);this.renderRoads();
  this.rockport.detachPlaced();release(this.items);
  const groups=Map.groupBy(w.objects.filter(o=>!o.hidden),o=>{
   const name=w.models[o.type]?.name??catalog.buildings.find(([id])=>id===o.type)?.[1]??o.type;
   return JSON.stringify([o.type,classificationFor(w.modelClassifications,'user',name)]);
  });const dummy=new T.Object3D();
  for(const [groupKey,objects] of groups){
   const [type,override]=JSON.parse(groupKey);
   const custom=this.custom.get(type);
   const layer=override??objectDefaultLayer(type,catalog,Boolean(custom));
   if(custom){
    for(const ob of objects){
     const copy=custom.clone();
     this.transform(copy,ob);copy.userData.id=ob.id;copy.userData.layer=layer;this.items.add(copy);
     copy.updateMatrixWorld(true);
     let index=0;
     copy.traverse(child=>{
      child.userData.shared=true;
      if(child.isMesh)this.rockport.attach('object:'+ob.id+':'+index++,child);
     });
     for(const guide of this.assemblyGuides.get(type)??[])copy.add(guide.clone());
    }
    continue;
   }
   if(!footprints[type])continue;
   const mesh=new T.InstancedMesh(asset(type),assetMaterial,objects.length);mesh.castShadow=mesh.receiveShadow=true;mesh.userData={shared:true,layer,ids:objects.map(o=>o.id)};
   objects.forEach((ob,i)=>{this.transform(dummy,ob);mesh.setMatrixAt(i,dummy.matrix);});mesh.computeBoundingSphere();this.items.add(mesh);
  }
  this.rockport.setEdits(w);
  this.syncLinkedWorlds(w.worldAssemblies??[]);
  this.rockport.root.visible=!w.projectSetup?.replaceBaseVisual;
  this.drawNetwork();this.zoning(this.grid);this.applyLayers();this.invalidate();
 }
 transform(mesh,o){mesh.position.fromArray(o.p);mesh.rotation.set(o.pitch??0,o.rotation,o.roll??0,'YXZ');mesh.scale.setScalar(o.scale);mesh.updateMatrix();}
 land(w,native){
  release(this.base);this.ground=null;this.terrainMeshes=[];
  for(const patch of w.groundPatches??[]){
   const terrain=this.makeGround(w,patch);
   this.terrainMeshes.push(terrain);this.base.add(terrain);terrain.updateMatrixWorld(true);
  }
  if(this.rockport.session){this.applyLayers();return;}
  const all=[...Object.values(w.nodes),...(native?.nodes??[]),...w.objects.map(o=>o.p),...w.strokes.map(s=>[s.x,0,s.z])];
  let cx=0,cz=0,size=1024;
  if(w.landscape==='source'&&all.length){const b=new T.Box3();all.forEach(p=>b.expandByPoint(vec(p)));cx=(b.min.x+b.max.x)/2;cz=(b.min.z+b.max.z)/2;size=Math.max(512,b.max.x-b.min.x,b.max.z-b.min.z)*1.12;}
  this.ground=this.makeGround(w,null,cx,cz,size);this.terrainMeshes.push(this.ground);this.base.add(this.ground);
  if(w.landscape==='coast'){
   const water=new T.Mesh(new T.PlaneGeometry(size,size),new T.MeshStandardMaterial({color:'#4a9393',roughness:.33,transparent:true,opacity:.85}));
   water.rotation.x=-Math.PI/2;water.position.y=-2.4;water.name='Sea';water.userData={ownMaterial:true,layer:'water'};this.base.add(water);
  }
  this.applyLayers();
 }
 makeGround(w,patch,cx=0,cz=0,size=1024){
  const n=Math.max(8,Math.min(256,Math.ceil(size/5.3)));
  const g=patch?patchMesh(patch):new T.PlaneGeometry(size,size,n,n).rotateX(-Math.PI/2).translate(cx,0,cz);
  const pos=g.attributes.position,colors=[];
  for(let i=0;i<pos.count;i++){
   const x=pos.getX(i),z=pos.getZ(i),h=terrainAt(w,x,z,patch,patch?pos.getY(i):null);pos.setY(i,h);
   const coastal=!patch&&w.landscape==='coast',shore=coast(x)-z;const c=new T.Color(coastal?(shore<.5?'#769997':shore<10?'#c8bb91':'#96a675'):'#97a58d');
   c.offsetHSL(.012*Math.sin(x/24),0,.032*Math.sin(x/17)*Math.cos(z/23)+.024*(noise(x,z)-.5));
   for(const s of w.strokes)if(paints[s.kind]&&(s.patch??null)===(patch?.id??null)){
    const t=Math.max(0,1-brushDistance(x,z,s));
    if(t)c.lerp(new T.Color(paints[s.kind]),Math.min(1,t*s.strength*2));
   }
   colors.push(c.r,c.g,c.b);
  }
  const config=w.groundMaterial?finishFor(w,null,'ground'):null,uv=g.attributes.uv;
  for(let i=0;i<uv.count;i++)uv.setXY(i,...(config?remapUV(pos.getX(i)/12,pos.getZ(i)/12,config):[pos.getX(i)/19,pos.getZ(i)/19]));
  g.setAttribute('color',new T.Float32BufferAttribute(colors,3));g.computeVertexNormals();
  const terrain=new T.Mesh(g,w.groundMaterial?surfaceMaterial(w,null,'ground'):this.groundMat);
  this.terrainCut.attach(terrain.material);
  if(patch?.matrix){terrain.matrixAutoUpdate=false;terrain.matrix.fromArray(patch.matrix);}
  terrain.name=patch?'New Ground '+patch.id:'Terrain';terrain.userData={layer:'terrain',slot:'ground',patch:patch?.id??null};terrain.receiveShadow=true;
  return terrain;
 }
 drawNetwork(){
  this.carpOverlay.race=this.layerVisible('carpRace');
  this.carpOverlay.traffic=this.layerVisible('carpTraffic');
  release(this.network);this.carpDrag=null;this.carpDragEdges=null;this.carpPaths=pathsFor(this.world,this.native);
  this.carpPickPaths=renderCarp(this.network,this.world,this.native,this.carpOverlay,this.carpPaths);
  const settings=JSON.stringify(this.carpOverlay);
  for(const linked of this.linkedWorlds.values()){
   const routeSettings=settings+':'+Boolean(linked.omitSanJuan);
   if(linked.carpSettings===routeSettings||!(linked.source.routes?.edges?.length||linked.source.routes?.criterionTraffic?.length))continue;
   release(linked.carpGuide);
   linked.carpGuide.position.y=.08;
   renderCarp(linked.carpGuide,emptyCarpWorld,linked.omitSanJuan?omitSanJuanRoutes(linked.source.routes):linked.source.routes,this.carpOverlay);
   linked.carpSettings=routeSettings;
  }
  this.traffic.previewPaths=null;
  this.traffic.rebuild(this.world,this.native,this.linkedWorlds.values());
 }
 previewCarpDrag(world,affected){
  if(!this.carpDrag){
   const affectedEdges=new Set(this.carpPaths.filter(affected));
   this.carpDragEdges=[...affectedEdges];
   release(this.network);
   renderCarp(this.network,this.world,this.native,this.carpOverlay,this.carpPaths.filter(edge=>!affectedEdges.has(edge)));
   this.carpDrag=new T.Group();this.network.add(this.carpDrag);
  }
  release(this.carpDrag);
  const paths=this.carpDragEdges.map(edge=>edge.kind==='carpEdge'?edgeAt(world,this.native,edge.id):
   draftEdge(world,this.native,world.carpDrafts.find(route=>route.id===edge.id))).filter(Boolean);
  renderCarp(this.carpDrag,{...world,paths:[]},this.native,this.carpOverlay,paths,false);
  this.traffic.previewPaths=paths;
  this.invalidate();
 }
 endCarpDrag(){
  if(!this.carpDrag)return;
  this.traffic.previewPaths=null;
  this.drawNetwork();this.invalidate();
 }
 nativePoint(i){return nodeAt(this.world,this.native,i);}
 renderRoads(){
  release(this.roads);
  const w=this.world,network=roadNetwork(w);
  const ground=this.structureGround();
  const frs=nativeRoadMeshes(w,ground);
  for(const model of roadModels(w,network,ground,null,frs,this.custom))this.roads.add(model);
  this.roadJoints=network.joints;this.streetGrids=new Map();
  for(const [id,samples] of frs?.samples??[]){
   const rows=frsStreetGrid(samples,w.grid);
   if(rows.length)this.streetGrids.set(id,rows);
  }
  this.terrainCut.build(w.roads,network,this.focus);
 }
 structureGround(){
  const targets=this.groundTargets();
  return (x,y,z)=>this.surfaceAt(x,z,y,targets,180);
 }
 refreshGroundStructures(){
  if(this.world?.roads.some(r=>['bridge','tunnel'].includes(profiles[r.type]?.[3]))){
   this.renderRoads();this.applyLayers();this.invalidate();
  }
 }
 zoning(enabled){
  this.grid=enabled;release(this.guides);if(!enabled)return this.invalidate();
  const w=this.world,coords=[],step=w.grid;
  for(const r of w.roads){
   if(['footpath','fence','metalFence','masonryWall'].includes(r.type))continue;
   const rows=this.streetGrids.get(r.id)??streetGrid(w,r);this.streetGrids.set(r.id,rows);
   const put=(row,offset)=>{
    const [x,y,z]=row.p,bank=row.bank??0,lateral=offset*Math.cos(bank);
    const a=x+row.nx*lateral,b=z+row.nz*lateral,level=y+offset*Math.sin(bank);
    coords.push(a,(r.drape?Math.max(level,terrainAt(w,a,b)):level)+.22,b);
   };
   for(let i=1;i<rows.length;i++)for(const sign of [-1,1]){
    const p=rows[i-1],q=rows[i],edge=p.extent+.5,next=q.extent+.5;
    put(p,sign*edge);put(p,sign*(edge+step*3));
    if(i===rows.length-1){put(q,sign*next);put(q,sign*(next+step*3));}
    for(let j=0;j<=3;j++){put(p,sign*(edge+step*j));put(q,sign*(next+step*j));}
   }
  }
  if(!coords.length)return this.invalidate();
  const geom=new T.BufferGeometry();geom.setAttribute('position',new T.Float32BufferAttribute(coords,3));const l=new T.LineSegments(geom,new T.LineBasicMaterial({color:'#e6e6c4',transparent:true,opacity:.38,depthWrite:false}));l.userData.ownMaterial=true;this.guides.add(l);this.invalidate();
 }
 pointerRay(e){
  const rect=this.canvas.getBoundingClientRect();
  this.ray.setFromCamera({x:(e.clientX-rect.left)/rect.width*2-1,y:1-(e.clientY-rect.top)/rect.height*2},this.camera);
  return this.ray.ray;
 }
 groundTargets(){
  const surfaces=[...(this.terrainMeshes??[]),...this.rockport.surfaces()];
  for(const linked of this.linkedWorlds.values())for(const mesh of linked.surfaces()){
   if(!mesh.parent)mesh.matrixWorld.copy(linked.root.matrixWorld);
   surfaces.push(mesh);
  }
  for(const root of this.items.children)if(root.visible&&root.userData.mapNg)
   root.traverse(mesh=>{if(mesh.userData.mapGround)surfaces.push(mesh);});
  return surfaces;
 }
 roadSurfacePoint(e){
  this.pointerRay(e);
  for(const hit of this.ray.intersectObjects(this.roads.children.filter(mesh=>mesh.visible),true)){
   const model=hit.object.parent;
   if(!model.userData.id||!['road','centerLane','zebra','median','walkL','walkR','sideL','sideR'].includes(hit.object.userData.slot))continue;
   const ground=this.ray.intersectObjects(this.groundTargets(),false).find(hit=>walkable(hit)&&!this.terrainCut.contains(hit.point));
   if(ground&&ground.distance+.45<hit.distance)return null;
   return {p:[hit.point.x,hit.point.y-.17,hit.point.z],id:model.userData.id,junction:model.userData.junction};
  }
  return null;
 }
 planePoint(e,height){
  return this.pointerRay(e).intersectPlane(new T.Plane(new T.Vector3(0,1,0),-height),new T.Vector3())?.toArray()??null;
 }
 terrainHit(e){
  this.pointerRay(e);
  return this.ray.intersectObjects(this.terrainMeshes??[],false)[0]??null;
 }
 placementSurface(e){
  this.pointerRay(e);
  const meshes=[];
  for(const root of [this.base,this.roads,this.items]){
   root.traverseVisible(mesh=>{
    if(!mesh.isMesh)return;
    for(let p=mesh;p&&p!==root;p=p.parent)if(p.userData.technical)return;
    meshes.push(mesh);
   });
  }
  const visibleHit=hit=>{
   const mesh=hit.object,m=Array.isArray(mesh.material)?mesh.material[hit.face.materialIndex]:mesh.material;
   return m?.visible&&!(mesh.userData.layer==='terrain'&&this.terrainCut.contains(hit.point));
  };
  let hit=this.ray.intersectObjects(meshes,false).find(visibleHit);
  for(const source of [this.rockport,...this.linkedWorlds.values()]){
   const next=source.pickIntersection(this.ray,null,visibleHit,mesh=>{
    const {layer,hash}=mesh.userData;
    return !['backdrop','shadows','race','barrierWalls'].includes(layer)&&!(layer==='props'&&source.raceWallTextures?.has(hash));
   });
   if(next&&(!hit||next.distance<hit.distance))hit=next;
  }
  return hit?.point.toArray()??null;
 }
 groundPoint(e){
  this.pointerRay(e);
  const hit=this.ray.intersectObjects(this.groundTargets(),false).find(item=>walkable(item)&&!this.terrainCut.contains(item.point));
  return hit?.point.toArray()??null;
 }
 surfaceAt(x,z,reference,targets=this.groundTargets(),reach=16){
  this.surfaceRay.ray.origin.set(x,reference+reach,z);
  this.surfaceRay.ray.direction.copy(this.probeDirection);
  this.surfaceRay.far=reach*2;
  let best=null;
  for(const hit of this.surfaceRay.intersectObjects(targets,false))
   if(walkable(hit)&&(best===null||Math.abs(hit.point.y-reference)<Math.abs(best-reference)))best=hit.point.y;
  return best;
 }
 pick(e,meshMode='draw',members=null,sourceOnly=false){
  this.selectionError=null;
  this.pointerRay(e);
  const authored=sourceOnly?[]:[...this.items.children,...this.roads.children,...this.terrainMeshes.filter(mesh=>mesh.userData.patch)].filter(o=>o.visible);
  for(const h of this.ray.intersectObjects(authored,true)){
   if(!h.object.visible||h.object.userData.technical)continue;
   if(members&&!members.has(h.object.userData.key))continue;
   if((meshMode!=='draw'&&meshMode!=='model'||members&&meshMode!=='model')&&h.object.userData.key?.startsWith('object:')&&this.rockport.meshes.has(h.object.userData.key))
    return this.rockport.pickHit(h,meshMode,members);
   let o=h.object;while(o){if(o.userData.patch)return {kind:'groundPatch',id:o.userData.patch};if(o.userData.branch)return {kind:'junction',id:o.userData.junction};if(o.userData.ids)return {kind:'object',id:o.userData.ids[h.instanceId]};
    if(o.userData.id)return {kind:o.userData.kind??'object',id:h.object.userData.road??o.userData.id,slot:h.object.userData.slot};o=o.parent;}
  }
  let nearest=null,source=null,bestPass=-1;
  for(const world of [this.rockport,...this.linkedWorlds.values()]){
   const hit=world.pickIntersection(this.ray,members);
   if(!hit)continue;
   const pass=world.pickPass(hit.object);
   if(pass>bestPass||pass===bestPass&&hit.distance<nearest.distance){nearest=hit;source=world;bestPass=pass;}
  }
  return source?.pickHit(nearest,meshMode,members)??null;
 }
 selectBox(x0,y0,x1,y1,mode,members){
  const screen=this.canvas.getBoundingClientRect();
  const l=(x0-screen.left)/screen.width*2-1,r=(x1-screen.left)/screen.width*2-1;
  const b=1-(y1-screen.top)/screen.height*2,t=1-(y0-screen.top)/screen.height*2;
  if(r-l<1e-5||t-b<1e-5)return [];
  const projection=new T.Matrix4().set(
   2/(r-l),0,0,-(r+l)/(r-l),0,2/(t-b),0,-(t+b)/(t-b),
   0,0,1,0,0,0,0,1).multiply(this.camera.projectionMatrix).multiply(this.camera.matrixWorldInverse);
  const layers=[this.rockport,...this.linkedWorlds.values()];
  const selected=layers.flatMap(world=>world.selectBox(projection,mode,members));
  if(members)return selected;
  const frustum=new T.Frustum().setFromProjectionMatrix(projection),bounds=new T.Box3(),matrix=new T.Matrix4();
  for(const root of this.items.children){
   if(!root.visible)continue;
   if(root.isInstancedMesh){
    if(!root.geometry.boundingBox)root.geometry.computeBoundingBox();
    for(const [index,id] of root.userData.ids.entries()){
     root.getMatrixAt(index,matrix);matrix.premultiply(root.matrixWorld);
     if(frustum.intersectsBox(bounds.copy(root.geometry.boundingBox).applyMatrix4(matrix)))selected.push({kind:'object',id});
    }
   }else if((mode==='draw'||mode==='model')&&root.userData.id&&frustum.intersectsBox(bounds.setFromObject(root))){
    selected.push({kind:'object',id:root.userData.id});
   }
  }
  for(const mesh of this.terrainMeshes){
   if(mesh.visible&&mesh.userData.patch&&frustum.intersectsBox(bounds.setFromObject(mesh)))
    selected.push({kind:'groundPatch',id:mesh.userData.patch});
  }
  return selected;
 }
 pickJunction(e){
  this.pointerRay(e);
  const roots=this.roads.children.filter(o=>o.visible&&o.userData.branch);
  for(const hit of this.ray.intersectObjects(roots,true)){
   for(let o=hit.object;o;o=o.parent)if(o.userData.branch)return o.userData.junction;
  }
  return null;
 }
 previewGroundDrag(matrix,ids){
  for(const mesh of this.terrainMeshes){
   const patch=this.world.groundPatches.find(p=>p.id===mesh.userData.patch);
   if(!patch||!ids.has(patch.id))continue;
   this.dragGround??=new Map();
   if(!this.dragGround.has(mesh))this.dragGround.set(mesh,{auto:mesh.matrixAutoUpdate,matrix:mesh.matrix.clone()});
   mesh.matrixAutoUpdate=false;mesh.matrix.copy(matrix).multiply(this.dragGround.get(mesh).matrix);mesh.matrixWorldNeedsUpdate=true;
  }
  this.invalidate();
 }
 showScope(scope){
  release(this.scopeGuide);
  if(scope){
   const {x0,x1,z0,z1,y}=scope,points=[[x0,y,z0],[x1,y,z0],[x1,y,z1],[x0,y,z1],[x0,y,z0]];
   const mesh=new T.Line(new T.BufferGeometry().setFromPoints(points.map(vec)),
    new T.LineDashedMaterial({color:'#9cf0d2',dashSize:4,gapSize:2,depthTest:false,transparent:true,opacity:.92}));
   mesh.computeLineDistances();mesh.userData.ownMaterial=true;mesh.renderOrder=20;this.scopeGuide.add(mesh);
  }
  this.invalidate();
 }
 overlayClear(){release(this.overlay);this.invalidate();}
 beginObjectDrag(objects){
  const ids=new Set(objects.map(o=>o.id));this.dragMeshes=[];
  for(const mesh of this.items.children){
   if(mesh.isInstancedMesh){
    mesh.userData.ids.forEach((id,index)=>{
     if(ids.has(id)){const original=new T.Matrix4();mesh.getMatrixAt(index,original);this.dragMeshes.push({mesh,index,original});}
    });
   }else if(ids.has(mesh.userData.id))this.dragMeshes.push({mesh,original:mesh.matrix.clone()});
  }
 }
 previewObjectDrag(matrix,parts=[]){
  this.applyObjectDrag(matrix);
  this.rockport.previewMeshTransforms(parts,matrix);
  for(const linked of this.linkedWorlds.values())linked.previewMeshTransforms(parts,matrix);
 }
 applyObjectDrag(matrix){
  const instanced=new Set();
  for(const {mesh,index,original} of this.dragMeshes??[]){
   const transformed=matrix?new T.Matrix4().multiplyMatrices(matrix,original):original;
   if(index===undefined){transformed.decompose(mesh.position,mesh.quaternion,mesh.scale);mesh.updateMatrixWorld(true);}
   else{mesh.setMatrixAt(index,transformed);instanced.add(mesh);}
  }
  for(const mesh of instanced){mesh.instanceMatrix.needsUpdate=true;mesh.computeBoundingSphere();}
  this.invalidate();
 }
 previewRoadDrag(w,roads){
  this.endObjectDrag();
  const ids=new Set(roads.map(r=>r.id)),nodes=new Set(roads.flatMap(r=>[r.a,r.b])),network=roadNetwork(w);
  for(const road of w.roads)if(nodes.has(road.a)||nodes.has(road.b))ids.add(road.id);
  const joints=network.joints.filter(j=>nodes.has(j.id));
  for(const {arms} of joints)for(const arm of arms)ids.add(arm.run.road.id);
  this.dragRoads=this.roads.children.filter(mesh=>mesh.userData.junction?nodes.has(mesh.userData.junction):ids.has(mesh.userData.id));
  for(const mesh of this.dragRoads)mesh.visible=false;
  const ground=this.structureGround();
  for(const model of roadModels(w,network,ground,ids,undefined,this.custom))this.overlay.add(model);
  this.invalidate();
 }
 endObjectDrag(){
  for(const [mesh,{auto,matrix}] of this.dragGround??[]){
   mesh.matrixAutoUpdate=auto;mesh.matrix.copy(matrix);mesh.matrixWorldNeedsUpdate=true;
  }
  this.dragGround=null;
  if(this.dragMeshes){this.applyObjectDrag(null);this.dragMeshes=null;}
  this.rockport.previewMeshTransforms([],null);
  for(const linked of this.linkedWorlds.values())linked.previewMeshTransforms([],null);
  if(this.dragRoads){this.dragRoads=null;this.applyLayers();}
 }
 project(p){
  const v=vec(p).project(this.camera),bounds=this.canvas.getBoundingClientRect();
  return [bounds.left+(v.x+1)*bounds.width/2,bounds.top+(1-v.y)*bounds.height/2];
 }
 outlineTriangles(points,color='#a6ef9b',xray=false){
  const coords=[];
  for(let i=0;i<points.length;i+=3)for(const j of [0,1,1,2,2,0])coords.push(...points[i+j]);
  if(!coords.length)return;
  const geom=new T.BufferGeometry();geom.setAttribute('position',new T.Float32BufferAttribute(coords,3));
  const mesh=new T.LineSegments(geom,new T.LineBasicMaterial({color,transparent:true,opacity:.78,depthTest:!xray,depthWrite:!xray}));
  mesh.renderOrder=5;mesh.userData.ownMaterial=true;this.overlay.add(mesh);this.invalidate();
 }
 line(points,c='#58e4fa'){const o=pathLine(points,c,.95);o.userData.ownMaterial=true;o.renderOrder=8;this.overlay.add(o);this.invalidate();}
 ring(p,r,color='#b6eff5'){this.line(Array.from({length:65},(_,i)=>[p[0]+r*Math.cos(i*Math.PI/32),p[1]+.3,p[2]+r*Math.sin(i*Math.PI/32)]),color);}
 ghostObject(type,p,rotation,scale,clash=false){
  const m=this.custom.get(type)?.clone()??assetMesh(type);
  const mat=new T.MeshBasicMaterial({color:clash?'#ff825e':'#68cbdc',transparent:true,opacity:.55,depthWrite:false});
  m.traverse(o=>{o.userData.shared=true;if(o.isMesh)o.material=mat;});m.userData.shared=true;
  const first=m.isMesh?m:m.getObjectByProperty('isMesh',true);if(first)first.userData.ownMaterial=true;
  this.transform(m,{p,rotation,scale});this.overlay.add(m);this.invalidate();
 }
 async decodeModel(id,data,format){
  const bytes=Uint8Array.from(atob(data),c=>c.charCodeAt(0));
  if(format==='w2p'){
   const {section,pivot,clusters}=decodePage(bytes),group=new T.Group();
   const mat=new T.MeshStandardMaterial({vertexColors:true,side:T.DoubleSide,roughness:.96});
   for(const c of clusters){
    const g=new T.BufferGeometry();g.setAttribute('position',new T.BufferAttribute(c.positions,3));g.setAttribute('normal',new T.BufferAttribute(c.normals,3));
    g.setAttribute('uv',new T.BufferAttribute(c.uv,2));g.setAttribute('color',new T.BufferAttribute(c.colors,3));g.setIndex(new T.BufferAttribute(c.indices,1));
    const mesh=new T.Mesh(g,mat);mesh.castShadow=mesh.receiveShadow=true;group.add(mesh);
   }
   group.name='W2C Section '+section;this.registerModel(id,group);return pivot;
  }
  const manager=new T.LoadingManager();manager.setURLModifier(url=>{if(!/^(blob:|data:)/.test(url))throw Error('外部参照を含む GLB です。Blender でリソースを埋め込んでください。');return url;});
  const r=await new GLTFLoader(manager).parseAsync(bytes.buffer,'');r.scene.traverse(o=>{
   o.castShadow=o.receiveShadow=true;
   if(format==='mapng'&&o.isMesh&&/^(?:center_terrain|terrain_)/i.test(o.name))o.userData.mapGround=true;
  });
  const bounds=new T.Box3().setFromObject(r.scene),pivot=bounds.getCenter(new T.Vector3());pivot.y=bounds.min.y;
  r.scene.position.sub(pivot);const root=new T.Group();root.add(r.scene);
  if(format==='mapng')root.userData.mapNg=true;
  this.registerModel(id,root);return pivot.toArray();
 }
 async encodeModel(mesh){
  const bytes=new Uint8Array(await new GLTFExporter().parseAsync(mesh,{binary:true,onlyVisible:true}));
  let raw='';for(let i=0;i<bytes.length;i+=16384)raw+=String.fromCharCode(...bytes.subarray(i,i+16384));
  return btoa(raw);
 }
 registerModel(id,mesh){
  const bounds=new T.Box3().setFromObject(mesh),size=bounds.getSize(new T.Vector3());if(bounds.isEmpty())throw Error('メッシュがありません。');
  mesh.userData.bounds=bounds;mesh.userData.footprint=[Math.max(.1,size.x),Math.max(.1,size.z)];this.custom.set(id,mesh);
 }
 async exportGLB(selected=null,forGame=false,extra=null,editedObjects=null){
  const scene=new T.Scene(),roads=new T.Group();
  const roadsOnly=forGame==='frs-mw-roads';
  const mw=forGame===true||forGame==='w2c-addon'||roadsOnly;
  let frsContacts=[];
  if(!forGame){scene.userData.zlModelClassifications=this.world.modelClassifications??[];scene.userData.zlClassificationPurpose="editor-display";}
  if(extra)scene.add(extra);
  if(!selected&&!roadsOnly){
   const base=this.base.clone();
   if(forGame)for(const mesh of base.children){
    if(mesh.userData.layer==='terrain')mesh.userData.zlCollision='ground';
    mesh.visible=true;
   }
   scene.add(base);
  }
  else if(selected?.kind==='groundPatch'){
   const mesh=this.terrainMeshes.find(o=>o.userData.patch===selected.id);
   if(mesh)scene.add(mesh.clone());
  }
  if(!selected||selected.kind==='road'){
   const network=roadNetwork(this.world);
   const ground=this.structureGround();
   const frs=nativeRoadMeshes(this.world,ground,mw&&!selected);
   for(const model of roadModels(this.world,network,ground,selected?new Set([selected.id]):null,frs,this.custom))roads.add(model);
   if(mw&&!selected)frsContacts=frs?.contacts??[];
   scene.add(roads);
  }
  if(forGame){
   const fences=new Set(this.world.roads.filter(road=>profiles[road.type]?.[3]==='fence').map(road=>road.id));
   roads.traverse(mesh=>{
    if(!mesh.isMesh||mw&&!selected&&mesh.parent?.userData.frsRoad)return;
    const contact=roadContactMaterial(mesh,fences);
    if(contact)mesh.userData.zlCollision=contact;
    if(mesh.userData.zlCollisionOnly)mesh.visible=true;
   });
  }
  for(const o of this.world.objects){
   if(roadsOnly||selected&&(selected.kind!=='object'||selected.id!==o.id))continue;
   const model=this.world.models[o.type];
   if(forGame&&(o.hidden||forGame!=='ug2'&&model?.format==='assembly'&&!editedObjects?.has(o.id)))continue;
   const placed=this.items.children.find(root=>root.userData.id===o.id);
   const obj=placed?.clone()??this.custom.get(o.type)?.clone()??assetMesh(o.type);
   for(const child of [...obj.children])if(child.userData.technical)obj.remove(child);
   obj.visible=true;
   this.transform(obj,o);obj.name=o.type+'_'+o.id;
   if(forGame)obj.traverse(mesh=>{
    if(!mesh.isMesh)return;
    if(mesh.userData.mapGround)mesh.userData.zlCollision='ground';
    else if(obj.userData.mapNg){
     for(let group=mesh;group&&group!==obj;group=group.parent)
      if(/building|barrier|fence/i.test(group.name)){mesh.userData.zlCollision='wall';break;}
    }else if(catalog.buildings.some(([id])=>id===o.type)||model?.category==='buildings')
     mesh.userData.zlCollision='wall';
   });
   scene.add(obj);
  }
  const entries=forGame&&forGame!=='w2c-addon'?placedContacts(this):[];
  const byMaterial=new Map();
  for(const {wall,surface,mwVertices} of frsContacts){
   const key=wall?'wall':surface;
   if(!byMaterial.has(key))byMaterial.set(key,{kind:wall?'wall':'floor',surface,triangles:[]});
   byMaterial.get(key).triangles.push(...mwVertices.map(([z,y,x])=>[x,y,z]));
  }
  const contacts=entries.map(contactMesh);
  for(const entry of byMaterial.values()){
   const mesh=contactMesh(entry);
   mesh.userData.zlFrsContact=entry.kind;
   contacts.push(mesh);
  }
  scene.add(...contacts);
  if(forGame&&new T.Box3().setFromObject(scene).isEmpty())return null;
  try{return new Uint8Array(await new GLTFExporter().parseAsync(scene,{binary:true,onlyVisible:true,maxTextureSize:forGame?4096:Infinity}));}
  finally{release(roads);for(const mesh of contacts){mesh.geometry.dispose();mesh.material.dispose();}}
 }
}
let thumbs;
const thumbCache=new Map();
export function thumbnail(type,custom){
 if(thumbCache.has(type))return thumbCache.get(type);
 if(!thumbs){
  const renderer=new T.WebGLRenderer({alpha:true,antialias:true,preserveDrawingBuffer:true});renderer.setSize(144,84,false);renderer.setClearColor(0,0);
  const scene=new T.Scene(),light=new T.DirectionalLight('#ffefd4',2.25);light.position.set(-4,8,5);scene.add(light,new T.HemisphereLight('#eefaff','#afc3bb',1.65));
  thumbs={renderer,scene,camera:new T.OrthographicCamera(-1,1,1,-1,.1,200)};
 }
 const {renderer,scene,camera}=thumbs,m=custom?.clone()??assetMesh(type),box=custom?.userData.bounds??m.geometry.boundingBox,center=box.getCenter(new T.Vector3());
 const rad=Math.max(.01,box.getSize(new T.Vector3()).length()*.39);camera.left=-rad*1.71;camera.right=rad*1.71;camera.top=rad;camera.bottom=-rad;camera.far=Math.max(200,rad*8);camera.updateProjectionMatrix();
 camera.position.copy(center).add(new T.Vector3(17,13,20).normalize().multiplyScalar(rad*4));camera.lookAt(center);scene.add(m);renderer.render(scene,camera);scene.remove(m);
 const url=renderer.domElement.toDataURL();thumbCache.set(type,url);return url;
}
