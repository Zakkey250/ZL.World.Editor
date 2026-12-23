import {chooseSanJuan,gameTile} from './game-cards.js';
import {sanJuanSection,sanJuanRoad,sanJuanNodeIds} from './san-juan.js';
import * as T from 'three';
import {CARP,edgeAt,draftEdge,draftFlags,pathsFor,curvePoints,routeFlags,nodeAt,criterionLanes} from './carp.js';
import {assetCategory,assetCategories} from './asset-categories.js';
import {View,thumbnail,roadMesh} from './view.js';
import {layerDefs,loadGameAsset,disposeGameAsset} from './rockport.js';
import {rangeBoundary} from './world-visibility.js';
import {modes,finishes,requiredPoints,laidSegments,connectCrossings,convertJunction,linePlacements,extendRoad,reverseRoad,roadEndTangent} from './road-tools.js';
import {surfaces,swatches,finishFor,surfaceTexturePreview,roadMaterialSlots,textureData,nativeRoadPaint,lanePaintOptions,loadRoadPaintCompanions} from './materials.js';
import {editTransform,selectionKey} from './selection.js';
import {classificationFor,objectClassificationName,objectDefaultLayer,objectTypeLayers,mergeClassifications,classificationLayerForRun} from './object-types.js';
import {copyFaceGeometry} from './mesh-copy.js';
import {canProjectToCitystate,exportCitystateProjection,projectionBase64} from './citystate-projection.js';
import {confirmSimilarAssets} from './similar-assets.js';
import {assemblyGuides} from './assembly-tech.js';
import {placedContacts,contactTriangles,showRoadContacts} from './contacts.js';
import {frsRoadInput} from './frs-road-builder.js';
import {fitRoads} from './grounding.js';
import {rowDimensions,standaloneRoadRows,streetBuildingPose,streetGrid,roadExtentAt} from './road-layout.js';
import {terrainPolygon,patchOutline} from './terrain.js';
import {seededRandom,buildingStyle,referenceImage,facadeBuilding} from './generated-building.js';
import {Gizmo} from './gizmo.js';
import {wireInspector,placeInspector,wireAssetDrawer} from './panels.js';
import {initStartMenu} from './start-menu.js';
import {ProjectLayers,eligible} from './project-layers.js';
import {layerOptions,showConverter} from './converter-ui.js';
import {initModulePanel,initPluginPanel} from './module-ui.js';
import {decodePersonalAsset} from './personal-assets.js';
import {LayerHighlight} from './layer-highlight.js';
import {beginActivity,withActivity} from './activity.js';
import {localMeshEdits} from './local-mesh-edits.js';
import {getLanguage,initStaticText,languagePreference,languages,numberText,setLanguage,statusText,t} from './i18n.js';
import {tabs,catalog,profiles,footprints,uid,mix,distance,length3,blank,demo,road,node,place,closestRoad,split,controls,cubic,roadPosition,roadSection,setRoadSection,moveNode,terrainAt,validate,importFrs,backwardLanes,roadMarkings,roadCenterLine,roadWalls,roadWallStyles,medianTypes,bankModes,roadHeading,roadPitch,rotateRoadNode,tiltRoadNode,setNodeBank} from './model.js';
import {roadSectionDefaults,roadNodeArms,roadNodeOverrides,setRoadNodeSection} from './model.js';

const $=s=>document.querySelector(s);
const el=(tag,text='',cls='')=>{const n=document.createElement(tag);if(text)n.textContent=statusText(text);if(cls)n.className=cls;return n;};
const userText=(tag,text,cls='')=>{const n=el(tag,'',cls);n.textContent=text;return n;};
const renderStaticText=initStaticText();
const icon=name=>{const i=el('i');i.style.setProperty('--icon','url(icons/'+name+'.svg)');i.ariaHidden='true';return i;};
for(const i of document.querySelectorAll('[data-i]'))i.style.setProperty('--icon','url(icons/'+i.dataset.i+'.svg)');
const viewport=$('#viewport'), drawer=$('#drawers'), measure=$('#measurement');
let api=null,apiScope=null,apiCorner=null,apiDraft=false,apiRevision=0,apiPolling=false,apiReceipt=null;
let world=demo(),native=null,tab='roads',mode='straight',selected=null,draft=[],moving=null,drawGrid=true,snap=false,align=false;
let freeRoad=true,workHeight=0,roadsideLock=false,endSnap=true,edgeOffset=1,edgeSide=1,wallHeight=1.8,wallTint='#647778',wallFacing=1,groundPoint=null,groundBrush='round';
let roadEndSnap=localStorage.getItem('zl-road-end-snap')!=='false';
let roadCenterSnap=localStorage.getItem('zl-road-center-snap')!=='false';
let lengthSnap=false,terrainMode='hybrid';
let placementHeight=null;
function drawingPlaneTool(){
 return roadBuilder()&&freeRoad&&mode!=='replace'&&!(tab==='linear'&&roadsideLock)||tab==='terrain'&&active()==='groundPatch';
}
function setDrawingHeight(value){
 placementHeight=value;
 if(tab==='terrain')target=value;else workHeight=value;
}
let carpMode='inspect',carpWiring='set',carpSnap=true,carpFree=false,carpAnchor='a',trafficZone=-1;
let buildingSnap=localStorage.getItem('zl-building-road-grid')!=='false';
const roadBuilder=()=>['roads','bridges','linear'].includes(tab);
const terrainBrush=()=>tab==='terrain'&&!['water','groundPatch','slope'].includes(active());
let rotation=0,scale=1,elevation=0,radius=18,strength=.7,target=0,chosen={},busy=false,dirty=false,savedDoc=null;
let roadCategory='すべて',parallel=0,gridSpacing=32,angleSnap=false,finish='normal';
let assetPlacement='single',assetSpacing=8,roadside='both';
let materialRoad=null,materialFaces=null,materialSlot='road',materialPicking=false;
let roadWallsOpen=null,wallCatalogueGame=null;
let meshMode='draw',plane={axis:0,distance:0,keep:1};
let groupEdit=null;
let contactMode='inspect',contactPoints=[],contactId=null,contactHeight=3,contactFaces='all',nativeContact=null;
let contactSurface='asphalt',contactTwoSided=true,contactPlane=false;
let past=[],future=[],lastPoint=null,drag=null,brushing=false,pointerXY=null,timer=0;
let drawerExit=null;
let games=[],assetSource='',assetPage=0,assetSearch='';
let projectLayers=null,layerMetaDirty=false;
let highlightLayer=null,highlightEffects=[],layerDrawing=null,highlightFrame=0;
function redrawLayer(){
 if(!highlightLayer||highlightFrame)return;
 highlightFrame=requestAnimationFrame(()=>{highlightFrame=0;layerDrawing?.draw(highlightEffects);});
}
function updateLayerHighlight(){
 if(!highlightLayer||!projectLayers){highlightEffects=[];layerDrawing?.clear();return;}
 highlightEffects=projectLayers.affected(world,availableGames(),highlightLayer);
 redrawLayer();
}
const availableGames=()=>new Set(games.filter(g=>g.path).map(g=>g.id));
const assetFilters=new Map();
let assetSwipe=0;
const reducedMotion=matchMedia('(prefers-reduced-motion: reduce)');
const tiltButtons='.dock button,#layers button,.camera-strip button';
document.addEventListener('pointermove',event=>{
 if(reducedMotion.matches||event.pointerType!=='mouse')return;
 const button=event.target.closest(tiltButtons);
 if(!button||button.disabled)return;
 const bounds=button.getBoundingClientRect();
 const x=T.MathUtils.clamp((event.clientX-bounds.left)/bounds.width-.5,-.5,.5);
 const y=T.MathUtils.clamp((event.clientY-bounds.top)/bounds.height-.5,-.5,.5);
 button.style.setProperty('--tilt-y',12*x+'deg');
 button.style.setProperty('--tilt-x',-12*y+'deg');
});
document.addEventListener('pointerout',event=>{
 const button=event.target.closest(tiltButtons);
 if(!button||event.relatedTarget instanceof Node&&button.contains(event.relatedTarget))return;
 button.style.removeProperty('--tilt-x');button.style.removeProperty('--tilt-y');
});
let fontSize=Math.max(11,Math.min(22,Number(localStorage.getItem('zl-font-size'))||14));
function setFontSize(value){
 fontSize=Math.max(11,Math.min(22,Math.round(value)));
 document.documentElement.style.setProperty('--ui-font-size',fontSize+'px');
 localStorage.setItem('zl-font-size',String(fontSize));
}
setFontSize(fontSize);
let assemblies=[],assemblyChoice=null,assemblyGame='',wholeWorldGames=[],wholeWorldChoice=null,wholeWorldHeight=0;
let assemblyHeightKey=null;
const gameLibraries=new Map(),gameThumbs=new Map(),assetPerPage=96;
let sunsetProfiles=[];
function lightingGame(){const s=view.rockport.session;return !s?'editor':s.carbon?'carbon':s.world?'world':s.undercover?'undercover':s.ug2?'ug2':'mw';}
function lightingOptions(){
 const game=lightingGame();return [...sunsetProfiles].sort((a,b)=>Number(b.game===game)-Number(a.game===game));
}
function lightingChoice(){
 const game=lightingGame(),options=lightingOptions(),stored=localStorage.getItem('zl-sunset-'+game);
 const id=stored??options.find(p=>p.game===game)?.id??'stock';
 const profile=options.find(p=>p.id===id);
 const t=localStorage.getItem('zl-sunset-time-'+game);
 return {game,id,profile,time:t===null?profile?.time??.72:Math.max(0,Math.min(1,Number(t)||0))};
}
function applyLighting(){const {profile,time}=lightingChoice();view.lighting(profile,time);}
function lightingSettings(panel){
 const {game,id,profile,time}=lightingChoice();
 const options=[['stock','標準の照明'],...lightingOptions().map(p=>[p.id,p.label+(p.game===game?'':'（共通使用）')])];
 selectOption(panel,'照明プロファイル',id,options,v=>{localStorage.setItem('zl-sunset-'+game,v);applyLighting();panels();});
 if(profile)number(panel,'時刻（24時間）',+(time*24).toFixed(2),0,24,.25,v=>{localStorage.setItem('zl-sunset-time-'+game,String(v/24));applyLighting();});
 if(game!=='editor'&&!sunsetProfiles.some(p=>p.game===game))
  panel.append(el('small',profile?'この作品では '+profile.label+' の照明データを共用しています。':'MWから読み込んだ SunSet を選択できます。'));
}
const refs=new Map();let request=1;
window.chrome?.webview?.addEventListener('message',e=>{const {id,value,error}=e.data,h=refs.get(id);if(h){refs.delete(id);if(error)h.reject(Error(error));else h.resolve(value);}});
window.chrome?.webview?.addEventListener('sharedbufferreceived',event=>{
 const buffer=event.getBuffer(),id=event.additionalData?.id,waiting=refs.get(id);
 try{
  if(waiting){refs.delete(id);waiting.resolve(buffer.slice(0));}
 }catch(error){waiting?.reject(error);}
 finally{window.chrome.webview.releaseBuffer(buffer);}
});
function host(op,arg=null){if(!window.chrome?.webview)return Promise.reject(Error('デスクトップ版から実行してください。'));
 const id=request++,end=['apiPoll','uiSettings','setDirty'].includes(op)?()=>{}:beginActivity('処理中…');
 return new Promise((resolve,reject)=>{refs.set(id,{resolve,reject});try{window.chrome.webview.postMessage({id,op,arg});}catch(error){refs.delete(id);reject(error);}}).finally(end);}
function notify(msg,ms=4700){const n=$('#notification');n.textContent=statusText(msg);n.hidden=false;clearTimeout(timer);timer=setTimeout(()=>n.hidden=true,ms);}
async function task(fn){if(busy)return;busy=true;try{return await withActivity(fn);}catch(e){console.error(e);notify(e.message,8500);return e.message;}finally{busy=false;}}
let view,gizmo,gizmoMode='move',roadAnchor='a';
let segmentProfileOpen=false;
try{
 view=new View(viewport,()=>{if(view){updateMap();drawGizmo();placeInspector($('#floating-properties .panel'),inspectorPivot());positionMaterialCard();}},status=>{
  const label=$('#streaming');label.hidden=!status;
  if(status)label.textContent=statusText((status.worldPort?'World → MW ':status.w2c?'W2CtoMW ':status.undercover?'Tri-City Bay ':status.ug2?'Bayview ':status.united?'World United ':status.world?'NFS World ':status.hpr?'Seacrest ':status.mw2012?'Fairhaven ':status.carbon?'Palmont ':'MW ')+status.loaded+'/'+status.wanted+' 区画'+(status.failed?' · 読込失敗 '+status.failed:''));
 },host);
 gizmo=new Gizmo($('#gizmo'),view);
 layerDrawing=new LayerHighlight(view);view.onSectionChange=redrawLayer;
}catch(e){notify('WebGL 2 を初期化できません。'+e.message,120000);throw e;}
function active(){return chosen[tab]??catalog[tab]?.[0]?.[0];}
function shot(){return {...structuredClone({...world,models:null,textures:null}),models:world.models,textures:world.textures};}
function remember(){past.push(shot());if(past.length>35)past.shift();future=[];}
function setDirty(d){if(d)apiRevision++;dirty=d;$('#dirty').hidden=!d;host('dirty',d).catch(()=>{});}
function changed(){setDirty(true);sync();}
function edit(fn){remember();fn();changed();}
function undo(redo=false){const from=redo?future:past,to=redo?past:future;if(!from.length)return;to.push(shot());world=from.pop();apiRevision++;cancel();selected=null;groupEdit=null;nativeContact=null;contactId=null;setDirty(layerMetaDirty||JSON.stringify(world)!==savedDoc);sync();}
function cancel(){apiCorner=null;apiDraft=false;view?.showScope(apiScope);draft=[];groundPoint=null;placementHeight=null;moving=null;materialPicking=false;wholeWorldChoice=null;if(drag?.gizmo)drag=null;measure.hidden=true;if(view.worldPreview){view.clearWorldPreview();updateMap();}view.endObjectDrag();view.endCarpDrag();view.overlayClear();}
function action(id){return document.getElementById(id);}
function button(text,fn,cls='',title=''){const b=el('button',text,cls);b.type='button';b.title=statusText(title||text);b.onclick=()=>{if(!busy)fn();};return b;}
function iconButton(name,label,fn){const b=button('',fn,'',label);b.setAttribute('aria-label',statusText(label));b.append(icon(name));return b;}
function setTab(t){
 cancel();materialGround=false;groupEdit=null;contactPoints=[];contactId=null;nativeContact=null;
 const junction=t==='junctions'&&selected?.kind==='junction'?selected:null;
 tab=t===tab?null:t;selected=tab==='junctions'?junction:null;
 if(tab==='assemblies'&&!assemblyGame)
  assemblyGame=view.rockport.session?.carbon?'carbon':assemblies[0]?.game??'';
 if(tab==='bridges'&&elevation===0)elevation=6;
 if(tab==='roads')elevation=0;
 if(tab==='carp'&&!view.layerVisible('carp')){view.setLayer('carp',true);updateLayers();}
 if(!tab&&drawer.childElementCount&&!matchMedia('(prefers-reduced-motion: reduce)').matches){
  drawerExit=drawer.animate([{opacity:1,translate:'0 0'},{opacity:0,translate:'0 12px'}],{duration:130,easing:'ease-in'});
  drawerExit.onfinish=panels;
 }else panels();
 view.zoning(drawGrid&&['roads','bridges','buildings','junctions'].includes(tab));viewport.focus();
 if(tab==='contacts')highlight();
 drawGizmo();
}
const nav=$('#tabs');for(const [id,title,symbol] of tabs){
 const b=button('',()=>setTab(id),'',title);b.dataset.tab=id;b.append(icon(symbol),el('span',title));nav.append(b);
 if(id==='assemblies')b.style.display='none';
}
async function refreshAssemblies(){
 assemblies=await host('assemblies');
 wholeWorldGames=(await host('listGames')).filter(game=>game.path);
 nav.querySelector('[data-tab="assemblies"]').style.display=assemblies.length||wholeWorldGames.length?'':'none';
 if(assemblyChoice&&!assemblies.some(entry=>entry.id===assemblyChoice))assemblyChoice=null;
 if(tab==='assemblies')panels();
}
async function loadAssembly(modelId,assemblyId){
 if(view.custom.has(modelId))return;
 const info=await host('openAssembly',assemblyId);
 const [group,buffer]=await Promise.all([loadGameAsset(host,info.token,0,false,'assemblyMesh'),
  info.generatedCollision?null:host('assemblyCollision',{token:info.token,key:0})]);
 view.assemblyGuides.set(modelId,assemblyGuides(group,info.routes,buffer));
 view.registerModel(modelId,group);
}
async function loadWholeWorld(reference){
 if(reference.file&&!reference.alignToBase&&view.linkedSources.has(reference.file))return view.linkedSources.get(reference.file);
 const source=await host('openWorldAssembly',reference);
 const sections=source.catalog.sections.filter(s=>s.id>=0&&!s.backdrop&&!s.libraryOnly);
 const samples=source.routes?.nodes?.length?source.routes.nodes:sections.map(s=>[s.x,s.y,s.z]);
 const median=axis=>samples.map(p=>p[axis]).sort((a,b)=>a-b)[Math.floor(samples.length/2)];
 const center=samples.length?[median(0),median(1),median(2)]:[0,0,0];
 source.pivot=source.legacyPivot??center;
 const distance=s=>Math.hypot(s.x-center[0],s.z-center[2]);
 const closest=sections.reduce((best,s)=>!best||distance(s)<distance(best)?s:best,null);
 const anchor=closest&&distance(closest)>150?[closest.x,closest.y,closest.z]:center;
 source.anchorHeight=anchor[1];source.placementPivot=[anchor[0],0,anchor[2]];
 const bounds=new T.Box3();
 for(const {drawBounds,bounds:b,x,y,z} of sections){
  const extent=drawBounds??b??[x,y,z,x,y,z];
  for(const offset of [0,3])bounds.expandByPoint(new T.Vector3(...extent.slice(offset,offset+3)));
 }
 for(const point of source.routes?.nodes??[])bounds.expandByPoint(new T.Vector3(...point));
 if(bounds.isEmpty())bounds.expandByPoint(new T.Vector3(...source.placementPivot));
 source.bounds=bounds;
 source.outline=[[bounds.min.x,0,bounds.min.z],[bounds.max.x,0,bounds.min.z],
  [bounds.max.x,0,bounds.max.z],[bounds.min.x,0,bounds.max.z]];
 view.linkedSources.set(source.file,source);
 return source;
}
function placeWholeWorld(p){
 if(!wholeWorldChoice)return;
 const {game,file,bytes,name,placementPivot:pivot,omitSanJuan}=wholeWorldChoice;
 view.clearWorldPreview();wholeWorldChoice=null;
 const id=uid();
 assemblyHeightKey='world:'+id;
 edit(()=>world.worldAssemblies.push({id,game,file,bytes,name,p,pivot,rotation,scale:1,omitSanJuan}));
}
function focusAssembly(item,span){
 const source=view.linkedSources.get(item.file);
 if(!source)return;
 const height=item.p[1]+(source.anchorHeight-(item.pivot??source.pivot)[1])*item.scale;
 view.focusRockport(item.p[0],item.p[2],span,height);
}
function sanJuanAssembly(panel,item){
 const section=el('div','','settings');
 section.append(el('strong','サンフアン島'),button(item.omitSanJuan?'島と遠景を復元':'島と遠景を削除',
  ()=>edit(()=>item.omitSanJuan=!item.omitSanJuan),'cmd'));
 panel.append(section);
}
function alignedUnitedReplacement(items){
 return world.projectSetup?.replaceBaseVisual&&world.projectSetup.startWorld?.game==='world-united'&&
  items.length===1&&items[0].game==='world-united'&&items[0].lockedBasis&&items[0].file===world.projectSetup.startWorld.file;
}
function wholeWorldPanel(list){
 if(view.rockport.session?.united)sanJuanAssembly(list,world);
 if(wholeWorldGames.length){
  list.append(el('strong','ワールドアセンブリ'));
  for(const game of wholeWorldGames){
   const pick=button(game.name,()=>task(async()=>{
    notify(game.name+' の区画を索引化しています',8000);
    const omitSanJuan=game.id==='world-united'?await chooseSanJuan():undefined;
    if(omitSanJuan===null)return;
    wholeWorldChoice={...await loadWholeWorld({game:game.id,file:game.path}),omitSanJuan};
    view.clearWorldPreview();assemblyChoice=null;panels();notify('ワールドの配置先をクリックしてください');
   }));
   pick.setAttribute('aria-pressed',String(wholeWorldChoice?.game===game.id));list.append(pick);
  }
  if(wholeWorldChoice){
   const {min,max}=wholeWorldChoice.bounds;
   list.append(el('small','配置範囲 '+((max.x-min.x)/1000).toFixed(2)+' × '+((max.z-min.z)/1000).toFixed(2)+' km'),
    button('視点の中心に配置',()=>placeWholeWorld([view.focus.x,wholeWorldHeight,view.focus.z]),'cmd'));
  }
 }
 for(const item of world.worldAssemblies){
  const section=el('details'),head=userText('summary',item.name);section.append(head);
  if(alignedUnitedReplacement([item]))section.open=true;
  if(!item.lockedBasis)['X','高さ','Z'].forEach((label,axis)=>number(section,label,item.p[axis],-100000,100000,1,v=>edit(()=>item.p[axis]=v)));
  if(!item.lockedBasis)number(section,'回転 °',(item.rotation*180/Math.PI).toFixed(1),-360,360,1,v=>edit(()=>item.rotation=v*Math.PI/180));
  if(!item.lockedBasis)number(section,'倍率',item.scale,.05,20,.05,v=>edit(()=>item.scale=v));
  toggle(section,'表示',!item.hidden,on=>edit(()=>item.hidden=!on));
  if(item.game==='world-united')sanJuanAssembly(section,item);
  section.append(button('配置位置へ移動',()=>focusAssembly(item,980),'cmd'),
   button('海抜0 mに合わせる',()=>edit(()=>{
    const source=view.linkedSources.get(item.file),pivot=item.pivot??source?.pivot;
    if(pivot&&!item.lockedBasis){item.pivot=[pivot[0],0,pivot[2]];item.p[1]=0;}
   }),'cmd'),
   button('ワールド内のメッシュを編集',()=>{
    if(item.hidden)return;
    setTab(null);groupEdit={linkedId:item.id,items:[]};
    focusAssembly(item,240);panels();highlight();
   },'cmd'),
   button('配置を削除',()=>edit(()=>world.worldAssemblies=world.worldAssemblies.filter(o=>o.id!==item.id)),'cmd'));
  list.append(section);
 }
}
function assemblyNumber(options,label,value,min,max,step,apply,live=false){
 const input=number(options,label,value,min,max,step,apply);
 input.setAttribute('aria-label',statusText(label));
 input.onkeydown=event=>{
  if(event.key!=='Enter')return;
  event.preventDefault();event.stopPropagation();input.blur();
 };
 if(live)input.oninput=()=>{
  const value=input.valueAsNumber;
  if(Number.isFinite(value)&&value>=min&&value<=max)apply(value);
 };
}
function assemblyPlacementPanel(options){
 const refresh=()=>{if(pointerXY)preview(pointerXY);};
 if(wholeWorldChoice||assemblyChoice){
  options.append(el('strong','アセンブリの配置'));
  if(wholeWorldChoice)assemblyNumber(options,'海抜オフセット m',wholeWorldHeight,-5000,5000,.1,value=>{
   wholeWorldHeight=value;refresh();
  },true);
  else assemblyNumber(options,'高さ m',workHeight,-100,5000,.1,value=>{workHeight=value;refresh();},true);
  assemblyNumber(options,'回転 °',rotation*180/Math.PI,-360,360,1,value=>{
   rotation=value*Math.PI/180;refresh();
  },true);
  options.append(button('配置を終了',()=>{
   assemblyChoice=null;wholeWorldChoice=null;view.clearWorldPreview();view.overlayClear();panels();updateMap();
  },'cmd'));
  return;
 }

 const choices=[
  ...world.worldAssemblies.map(item=>({key:'world:'+item.id,item,name:item.name})),
  ...world.objects.filter(item=>world.models[item.type]?.format==='assembly')
   .map(item=>({key:'object:'+item.id,item,name:world.models[item.type].name}))
 ];
 const selected=choices.find(({key})=>key===assemblyHeightKey)??choices.at(-1);
 if(!selected){
  options.append(el('strong','アセンブリの配置'));
  return;
 }
 options.append(el('strong','配置済みアセンブリ'));
 selectOption(options,'高さを調整するアセンブリ',selected.key,
  choices.map(({key,name},index)=>[key,(index+1)+' · '+name]),key=>{assemblyHeightKey=key;panels();});
 const {item}=selected;
 if(item.lockedBasis){
  options.append(el('small','基準ワールドに固定されています。'));
 }else{
  assemblyNumber(options,'高さ m',item.p[1],-100000,100000,.1,value=>{
   if(value!==item.p[1])edit(()=>item.p[1]=value);
  });
 }
}
function assemblyPanel(options){
 const categories=[['ug2','Underground 2'],['carbon','Carbon']]
  .filter(([id])=>assemblies.some(entry=>entry.game===id));
 if(!categories.some(([id])=>id===assemblyGame))assemblyGame=categories[0]?.[0];
 const entries=assemblies.filter(entry=>entry.game===assemblyGame);
 const panel=titlePanel('アセンブリ','boxes',entries.length+' 件');
 const filters=el('div','','settings');
 for(const [id,label] of categories){
  const b=button(label,()=>{assemblyGame=id;assemblyChoice=null;panels();});
  b.setAttribute('aria-pressed',String(id===assemblyGame));filters.append(b);
 }
 const list=el('div','','settings');
 for(const entry of entries){
  const pick=button(entry.name,()=>task(async()=>{
   notify(entry.name+' を読み込んでいます',8000);
   await loadAssembly('assembly-'+entry.id,entry.id);
   assemblyChoice=entry.id;wholeWorldChoice=null;view.clearWorldPreview();panels();notify(entry.name+' の配置先をクリックしてください');
  }));
  pick.setAttribute('aria-pressed',String(entry.id===assemblyChoice));list.append(pick);
 }
 wholeWorldPanel(list);
 panel.append(filters,list);
 assemblyPlacementPanel(options);
 drawer.append(options,panel);
}
const layerDock=$('#layers');
const carpLayers=['carpRace','carpTraffic'];
function setCarpLayer(id,visible){
 if(visible&&!view.layerVisible('carp'))view.setLayer('carp',true);
 view.setLayer(id,visible);
 if(selected&&(selected.kind==='native'&&!view.layerVisible('carpRace')||
    ['carpEdge','carpDraft','criterionLane'].includes(selected.kind)&&
    !view.carpPickPaths.some(({edge})=>edge.kind===selected.kind&&edge.id===selected.id))){
  selected=null;highlight();
 }
 updateLayers();
 if(tab==='carp')panels();
}
for(const [id,title,symbol] of layerDefs){
 const toggle=iconButton(symbol,title,()=>{
  if(carpLayers.includes(id)&&!view.layerVisible('carp'))view.setLayer('carp',true);
  const state=view.cycleLayer(id),enabled=state!=='hidden';
  if(id==='tunnelRoof')localStorage.setItem('zl-tunnel-roof',String(enabled));
  if(id==='carp'&&!enabled&&['native','carpEdge','carpDraft','criterionLane'].includes(selected?.kind)){
   selected=null;cancel();panels();highlight();
  }
  if(!enabled&&selectionItems().some(item=>item.kind==='meshPart'||item.kind==='object')){
   selected=null;cancel();panels();highlight();
  }
  updateLayers();
  if(id==='assetLibrary')updateMap(true);
 });
 toggle.dataset.layer=id;toggle.removeAttribute('title');
 toggle.append(el('span',title,'layer-tip'));
 layerDock.append(toggle);
}
function updateLayers(){
 const full=Boolean(view.rockport.session||view.linkedWorlds.size);
 for(const b of layerDock.children){
  const id=b.dataset.layer;
  b.hidden=id==='race'||(id==='assetLibrary'?!view.rockport.session?.ug2:!full&&['signs','backdrop','shadows','barrierWalls'].includes(id));
  b.setAttribute('aria-pressed',String(view.layerVisible(id)&&(!carpLayers.includes(id)||view.layerVisible('carp'))));
  b.dataset.state=view.layerState(id);
  b.ariaLabel=t(layerDefs.find(([key])=>key===id)[1])+' · '+t({visible:'表示',blink:'点滅',hidden:'非表示'}[view.layerState(id)]);
  b.querySelector('.layer-tip').textContent=b.ariaLabel;
 }
 $('#game-preview').hidden=!view.rockport.session;
 $('#game-preview').setAttribute('aria-pressed',String(Boolean(view.rockport.gamePreview)));
}
function row(parent,label,control){const l=el('label','','option');l.append(el('span',label),control);parent.append(l);}
function number(parent,label,val,min,max,step,set,placeholder=''){
 const input=el('input');input.type='number';Object.assign(input,{value:val,min,max,step});
 input.placeholder=placeholder;
 input.onchange=()=>{
  const n=input.valueAsNumber;
  if(Number.isFinite(n)){input.value=Math.min(max,Math.max(min,n));set(+input.value);}
  else if(placeholder&&!input.validity.badInput)set(null);
  else input.value=val;
 };
 row(parent,label,input);
}
function toggle(parent,label,val,set){const input=el('input');input.type='checkbox';input.checked=val;input.onchange=()=>set(input.checked);row(parent,label,input);}
function titlePanel(title,symbol,count=''){
 const p=el('section','','panel library'),h=el('div','','head');h.append(icon(symbol),el('h2',title),el('small',count),iconButton('x','閉じる',()=>setTab(tab)));p.append(h);return p;
}
const materialDialog=$('#material-editor');
let materialKey='',closedMaterial='',materialPart=0,materialOptions=[],materialGround=false;
const previewTextures=new Map();
function positionMaterialCard(){
 if(!materialDialog||materialDialog.hidden)return;
 const inspector=$('#floating-properties .panel'),pivot=inspectorPivot(),w=materialDialog.offsetWidth||242;
 const p=inspector?.getBoundingClientRect();
 const left=p?(p.left+p.width*.5<innerWidth*.5?p.right+8:p.left-w-8):74;
 const fits=p&&left>12&&left+w<innerWidth-12&&(!pivot||Math.abs(left+w*.5-pivot[0])>135);
 const x=fits?left:(p&&p.left>innerWidth/2?74:innerWidth-w-64);
 materialDialog.style.left=Math.max(12,Math.min(innerWidth-w-12,x))+'px';
 materialDialog.style.top=Math.max(84,Math.min((p?.top??126)+30,innerHeight-materialDialog.offsetHeight-87))+'px';
}
$('#material-close').onclick=()=>{materialGround=false;closedMaterial=materialKey;materialDialog.hidden=true;};
function showMaterials(road=null,faces=null){
 materialGround=!road&&!faces;closedMaterial='';
 if(materialGround){materialRoad=null;materialFaces=null;materialSlot='ground';materialOptions=[];}
 else refreshMaterialSelection();
 materialDialog.hidden=false;renderMaterialFields();positionMaterialCard();
}
function refreshMaterialSelection(){
 if(!selected){
  materialKey='';closedMaterial='';if(!materialGround)materialDialog.hidden=true;
  return;
 }
 if(!['road','object','group','multi','meshPart'].includes(selected.kind)){materialDialog.hidden=true;return;}
 materialGround=false;
 const key=selected.kind==='multi'?selectionItems().map(selectionKey).join('|'):selectionKey(selected)+(selected.slot??'');
 if(key!==materialKey){
  materialKey=key;closedMaterial='';materialPart=0;
  materialSlot=surfaces.some(([slot])=>slot===selected.slot)?selected.slot:'road';
 }
 materialRoad=selected.kind==='road'?selected.id:null;
 const items=selectionItems();
 materialOptions=items.flatMap(item=>{
  if(item.kind==='meshPart')return [{...item,name:item.key.startsWith('object:')?'配置メッシュ':layerDefs.find(l=>l[0]===item.layer)?.[1]??'ワールドメッシュ'}];
  if(item.kind!=='object')return [];
  const object=world.objects.find(o=>o.id===item.id);
  const keys=[...view.rockport.meshes.keys()].filter(k=>k.startsWith('object:'+item.id+':'));
  return keys.length?keys.map((key,i)=>({key,faces:null,name:labelOf(object?.type)+' · '+(i+1)})):[{key:null,name:labelOf(object?.type)}];
 });
 materialPart=Math.min(materialPart,Math.max(0,materialOptions.length-1));
 materialFaces=materialOptions[materialPart]?.key?[materialOptions[materialPart]]:null;
 if(!materialPicking&&closedMaterial!==materialKey){materialDialog.hidden=false;renderMaterialFields();positionMaterialCard();}
}
function setFinish(road,slot,value,faces=materialFaces){
 const asset=textureData(world,value.texture);
 if(asset&&!world.textures[value.texture]){
  const texture=uid();
  world.textures[texture]=asset;value={...value,texture};
 }
 if(faces){
  for(const item of faces)world.meshPatches.push({key:item.key,faces:item.faces,surface:value});
  return;
 }
 if(slot==='ground'){world.groundMaterial=value;return;}
 road.materials??={};
 if(slot==='road'&&road.materials.road?.texture!==value.texture)road.materialMarkings=false;
 road.materials[slot]=value;
}
function setCenterLine(road,style){
 if(style==='auto'){delete road.centerLine;delete road.centerLineEnabled;return;}
 road.centerLine=style;road.centerLineEnabled=style!=='none';
}
function renderMaterialFields(){
 const pane=$('#material-fields');pane.replaceChildren();
 const r=world.roads.find(o=>o.id===materialRoad);
 if(r){
  const slots=roadMaterialSlots(r,profiles[r.type][3]);
  if(!slots.length)return;
  if(!slots.includes(materialSlot))materialSlot=slots[0];
  const choices=el('div','','road-surface-picker');choices.setAttribute('role','group');choices.ariaLabel=t('編集する面');
  for(const key of slots){
   const label=surfaces.find(([id])=>id===key)[1];
   const pick=button(label,()=>{materialSlot=key;renderMaterialFields();
    pane.querySelector(`[data-surface="${key}"]`)?.focus();},'cmd');
   pick.dataset.surface=key;pick.setAttribute('aria-pressed',String(materialSlot===key));choices.append(pick);
  }
  pane.append(choices);
  if(materialSlot==='centerLine')toggle(pane,'センターラインを表示',roadCenterLine(r)!=='none',v=>edit(()=>setCenterLine(r,v?'solid':'none')));
  if(materialSlot==='zebra')toggle(pane,'センターゼブラを表示',r.medianType==='zebra',v=>edit(()=>r.medianType=v?'zebra':'none'));
  if(materialSlot==='wallL'||materialSlot==='wallR'){
   const left=materialSlot==='wallL';
   toggle(pane,left?'左壁を設置':'右壁を設置',roadWalls(r)[left?'left':'right'],v=>edit(()=>r[left?'wallLeft':'wallRight']=v));
  }
 }
 if(materialOptions.length>1){
  const meshes=el('select');meshes.ariaLabel=t('テクスチャを表示するメッシュ');
  materialOptions.forEach((item,i)=>{const o=el('option',item.name);o.value=i;meshes.append(o);});
  meshes.value=materialPart;meshes.onchange=()=>{materialPart=Number(meshes.value);refreshMaterialSelection();};
  row(pane,'メッシュ',meshes);
 }
 if(!r&&!materialGround&&!materialFaces){
  pane.append(el('div',materialOptions[materialPart]?.name??'選択メッシュ','texture-preview'),el('small','頂点色・単色マテリアル'));
  return;
 }
 const side=materialSlot.slice(0,-1),direction=materialSlot.at(-1);
 if(r&&side&&['walk','side'].includes(side))
  toggle(pane,'反対側をミラー',r.mirrors?.[side]===direction||r.mirrors?.[side]===true&&direction==='R',v=>{
   edit(()=>{r.mirrors??={};r.mirrors[side]=v?direction:false;});renderMaterialFields();
  });
 const surfacePatch=materialFaces&&world.meshPatches.findLast(patch=>patch.surface&&materialFaces.some(item=>item.key===patch.key&&(!patch.faces||item.faces?.every(face=>patch.faces.includes(face)))));
 const original=materialFaces&&!surfacePatch,materialEntry=materialFaces&&view.meshEntry(materialFaces[0].key);
 const config=surfacePatch?.surface??(original?{texture:'',rotation:0}:finishFor(world,r,materialSlot));
 if(r&&side==='walk'&&!config.mirror)
  toggle(pane,'この歩道のテクスチャを左右反転',Boolean(config.flipU),v=>edit(()=>setFinish(r,materialSlot,{...config,flipU:v})));
 const preview=el('div','','texture-preview'),img=el('img'),caption=el('span','','source');img.alt='';
 preview.append(img,caption);pane.append(preview);
 if(config.texture){
  img.src=surfaceTexturePreview(world,config.texture);
  if(Boolean(config.mirror)!==Boolean(config.flipU))img.style.transform='scaleX(-1)';
  caption.textContent=world.textures[config.texture]?.name??t(swatches.find(s=>s[0]===config.texture)?.[1]??config.texture);
 }else if(original){
  const key=materialFaces[0].key,nativeHash=materialEntry?.mesh.userData.hash;
  caption.textContent=nativeHash?'NFS '+nativeHash.toString(16).toUpperCase().padStart(8,'0'):materialEntry?.material.map?t('オリジナル'):t('頂点色・単色マテリアル');
  const id=(view.rockport.session?.token??'placed')+':'+key;
  if(!previewTextures.has(id)){
   previewTextures.set(id,view.sampleMeshTexture(key).catch(()=>null));
   if(previewTextures.size>48)previewTextures.delete(previewTextures.keys().next().value);
  }
  previewTextures.get(id).then(result=>{if(result&&img.isConnected)img.src=result.data;});
 }
 const picker=el('select');picker.setAttribute('aria-label',t('テクスチャ'));
 const centerLane=r&&materialSlot==='centerLane';
 const slot=materialSlot,currentTexture=centerLane&&!r.materials?.centerLane?'':config.texture;
 const game=r&&view.rockport.session?view.rockport:null;
 const search=el('input');search.type='search';search.placeholder=t('名前・ハッシュ');
 function fillTextures(){
  picker.replaceChildren();
  if(centerLane){
   const o=el('option',nativeRoadPaint(world,finishFor(world,r,'road').texture)==='divider'?'ゲームの中央車線を自動適用':'路面と共通');
   o.value='';picker.append(o);
  }
  if(materialFaces){const o=el('option','オリジナル');o.value='';o.disabled=true;picker.append(o);}
  for(const [id,name] of [...swatches,...Object.entries(world.textures).map(([id,value])=>[id,value.name])]){
   const option=el('option',name);option.value=id;picker.append(option);
  }
  if(game){
   const choices=game.roadTextures(slot,search.value),group=el('optgroup');group.label=t('ゲーム内テクスチャ');
   for(const {hash,name} of choices){const option=userText('option',name);option.value='nfs:'+hash;group.append(option);}
   if(choices.length)picker.append(group);
  }
  picker.value=currentTexture;
 }
 fillTextures();picker.disabled=Boolean(config.mirror);
 if(game&&!config.mirror){search.oninput=fillTextures;row(pane,'ゲーム内テクスチャを検索',search);}
 let request=0;
 picker.onchange=async()=>{
  const value=picker.value,seq=++request;
  if(game&&value.startsWith('nfs:')){
   const current=world,session=game.session;
   const hash=Number(value.slice(4));
   const periods=game.roadTexturePeriods(hash,roadPosition(world,r,.5));
   const sample=await game.sampleGameTexture(hash).catch(()=>null);
   if(world!==current||game.session!==session||seq!==request||!picker.isConnected||picker.value!==value)return;
   if(!sample){notify('ゲーム内テクスチャを読み込めません');picker.value=currentTexture;return;}
   edit(()=>{
    const texture=Object.keys(world.textures).find(id=>world.textures[id].native&&world.textures[id].data===sample.data)??uid();
    world.textures[texture]=sample;setFinish(r,slot,{...config,...periods,texture});
   });
  }else edit(()=>{
   if(centerLane&&!value)delete r.materials.centerLane;
   else setFinish(r,slot,{...config,texture:value});
  });
 };
 row(pane,'テクスチャ',picker);
 if(!config.mirror){
  if(r&&['road','centerLane','centerLine','zebra','median','walkL','walkR','sideL','sideR','wall','wallL','wallR','bridge','tunnel'].includes(materialSlot)){
   const roadSurface=materialSlot==='road',center=['zebra','median'].includes(materialSlot),mark=slot==='centerLine',wall=['wallL','wallR'].includes(slot);
   const walk=materialSlot==='walkL'||materialSlot==='walkR',side=materialSlot==='sideL'||materialSlot==='sideR';
   const label=roadSurface||centerLane?'横の周期 m（0＝1車線幅）':center?'横の周期 m（0＝分離帯幅）':
    walk?'横の周期 m（0＝歩道幅）':side?'横の周期 m（0＝側道幅）':'横の周期 m';
   const autoWidth=center||centerLane||mark||wall||roadSurface||walk||side;
   const baked=nativeRoadPaint(world,config.texture);
   const widthLabel=mark?'横の周期 m（0＝線幅）':wall?'横の周期 m（0＝壁高）':label;
   if(!(baked==='shoulder'&&side||baked&&(roadSurface||centerLane)))
    number(pane,widthLabel,config.tileAcross??(autoWidth?0:4),autoWidth?0:.05,200,.05,
     v=>edit(()=>setFinish(r,materialSlot,{...config,tileAcross:v})));
   number(pane,'縦の周期 m',config.tileAlong??(mark?8:4),.05,500,.05,
    v=>edit(()=>setFinish(r,materialSlot,{...config,tileAlong:v})));
   const image=textureData(world,config.texture),legacy=image?.name?.match(/^NFS ([0-9A-F]{8})$/i);
   const hash=image?.hash??(legacy?parseInt(legacy[1],16):0);
   if(hash&&game)pane.append(button('ゲームの周期を適用',()=>{
    const periods=game.roadTexturePeriods(hash,roadPosition(world,r,.5));
    if(periods)edit(()=>setFinish(r,slot,{...config,...periods}));
    else notify('近くの面から周期を取得できません。スポイトでゲーム内の面を指定してください。');
   },'cmd'));
  }
  if(config.texture){
   number(pane,'UV回転 °',config.rotation,-360,360,15,v=>edit(()=>setFinish(r,materialSlot,{...config,rotation:v})));
   pane.append(button('90°回転',()=>edit(()=>setFinish(r,materialSlot,{...config,rotation:(config.rotation+90)%360})),'cmd'));
  }
  pane.append(button('スポイト',()=>{
   materialDialog.hidden=true;materialPicking=true;viewport.focus();drawGizmo();hint();
  },'cmd',r?t('{0}のテクスチャを採取',t(surfaces.find(([key])=>key===slot)[1])):'スポイト'));
  const input=el('input');input.type='file';input.accept='image/png,image/jpeg,image/webp';input.hidden=true;
  input.onchange=async()=>{
   const file=input.files[0];if(!file)return;
   const current=world,slot=materialSlot,faces=materialFaces;
   if(file.size>6*1024*1024||!['image/png','image/jpeg','image/webp'].includes(file.type)){notify('6 MB以内のPNG・JPEG・WebPを選択してください');return;}
   try{
    const image=await createImageBitmap(file);image.close();
    const data=await new Promise((resolve,reject)=>{const reader=new FileReader();reader.onload=()=>resolve(reader.result);reader.onerror=reject;reader.readAsDataURL(file);});
    if(current!==world||r&&!world.roads.includes(r))return;
    const key=uid();edit(()=>{world.textures={...world.textures,[key]:{data,name:file.name}};setFinish(r,slot,{texture:key,rotation:0},faces);});
    renderMaterialFields();
   }catch{notify('テクスチャ画像を読み込めません');}
  };
  pane.append(input,button('画像を追加',()=>input.click(),'cmd'));
 }
}
function sampleMaterial(e){
 const target=world.roads.find(o=>o.id===materialRoad);
 const current=world,slot=materialSlot,faces=materialFaces;
 const hit=view.pick(e,'face',null,e.altKey);
 const source=hit?.kind==='road'&&world.roads.find(r=>r.id===hit.id);
 const altered=hit?.kind==='meshPart'&&world.meshPatches.findLast(patch=>patch.key===hit.key&&patch.surface&&(!patch.faces||patch.faces.includes(hit.faces[0])));
 const config=altered?altered.surface:source?finishFor(world,source,hit.slot==='line'?'road':hit.slot??'road'):
  !hit&&!view.rockport.session?finishFor(world,null,'ground'):null;
 materialPicking=false;
 if(config)edit(()=>setFinish(target,slot,{texture:config.texture,rotation:config.rotation,
  flipU:Boolean(config.mirror)!==Boolean(config.flipU),tileAcross:config.tileAcross,tileAlong:config.tileAlong},faces));
 else if(hit?.kind==='meshPart')return task(async()=>{
  try{
   const periods=target&&view.meshWorld(hit.key)?.texturePeriodsAt(hit.key,hit.faces?.[0]);
   const sampled=await view.sampleMeshTexture(hit.key);
   if(!sampled){notify('この面には採取できるテクスチャがありません');return;}
   if(current!==world||target&&!world.roads.includes(target))return;
   const key=uid();edit(()=>{world.textures={...world.textures,[key]:sampled};setFinish(target,slot,{texture:key,rotation:0,...periods},faces);});
  }finally{restoreMaterialCard();}
 });
 else notify('この面には採取できるテクスチャがありません');
 restoreMaterialCard();
}
function restoreMaterialCard(){
 renderMaterialFields();materialDialog.hidden=false;positionMaterialCard();hint();highlight();
}
function selectionItems(){
 if(!selected)return [];
 if(selected.kind==='group')return world.groups.find(group=>group.id===selected.id)?.items??[];
 return selected.kind==='multi'?selected.items:[selected];
}
let selectionClassification=null,baseClassificationRules=[];
host('classificationRules').then(rules=>{baseClassificationRules=rules;
 world.modelClassifications=mergeClassifications(world.modelClassifications??[],rules);view?.sync(world,native);
}).catch(error=>console.error(error));
async function prepareSelectionClassification(){
 selectionClassification=null;
 const owner=selected,items=selectionItems();if(!items.length||!['meshPart','object','multi'].includes(owner?.kind))return;
 const item=items[0];
 if(item.kind==='object'){
  if(items.length!==1)return;
  const object=world.objects.find(object=>object.id===item.id);if(!object)return;
  const name=objectClassificationName(object.type,world.models,catalog);
  selectionClassification={owner,game:'user',name,layer:classificationFor(world.modelClassifications,'user',name)??
   objectDefaultLayer(object.type,catalog,view.custom.has(object.type))};return;
 }
 if(items.some(item=>item.kind!=='meshPart'))return;
 const source=view.meshWorld(item.key);if(!source||items.some(item=>view.meshWorld(item.key)!==source))return;
 const runs=items.flatMap(item=>{const entry=view.meshEntry(item.key),faces=item.faces&&new Set(item.faces);
  return entry?.modelRuns?.filter(run=>!faces||[...faces].some(face=>face>=run.FirstFace&&face<run.FirstFace+run.Faces))??[];});
 if(items.length>1&&new Set(runs.map(run=>run.Instance)).size!==1)return;
 const names=new Set(runs.map(run=>run.Name.toUpperCase()));if(names.size!==1||selected!==owner)return;
 const name=runs[0].Name,game=source.classificationGame;
 selectionClassification={owner,game,name,layer:classificationLayerForRun(world.modelClassifications,game,runs[0],runs[0].Layer[0].toLowerCase()+runs[0].Layer.slice(1))};
}
function canSetSelectionLayerOverride(){return selected===selectionClassification?.owner;}
function selectionLayerOverride(){return canSetSelectionLayerOverride()?selectionClassification.layer:null;}
async function setSelectionLayerOverride(layer){
 if(!canSetSelectionLayerOverride()||layer!==null&&!objectTypeLayers.has(layer))return;
 const chosen=selectionClassification;
 const documentWorld=world;
 const similar=layer===null?[]:await confirmSimilarAssets(view,world,chosen.name,t(layerDefs.find(([id])=>id===layer)?.[1]??layer));
 if(similar===null||selected!==chosen.owner||world!==documentWorld){panels();return;}
 const names=[chosen.name,...similar],nameSet=new Set(names.map(name=>name.toUpperCase()));
 await task(async()=>{
  const rules=await host('classificationSetBatch',{game:chosen.game,names,layer});
  baseClassificationRules=rules;
  if(world!==documentWorld)return;
  edit(()=>{
   const others=(world.modelClassifications??[]).filter(rule=>!nameSet.has((rule.Name??rule.name).toUpperCase()));
   world.modelClassifications=mergeClassifications(layer===null?others:[...others,...names.map(Name=>({Game:'*',Name,Layer:layer}))],rules);
   if(layer==='props'){
    const detach=item=>{
     const objectId=item.kind==='object'?item.id:item.kind==='meshPart'&&item.key.startsWith('object:')?item.key.split(':',3)[1]:null;
     if(objectId!==null){
      const object=world.objects.find(object=>object.id===objectId);
      return object&&nameSet.has(objectClassificationName(object.type,world.models,catalog).toUpperCase())?null:item;
     }
     if(item.kind!=='meshPart')return item;
     const entry=view.meshEntry(item.key),source=view.meshWorld(item.key);
     if(!entry)return item;
     const ranges=entry.modelRuns?.filter(run=>nameSet.has(run.Name.toUpperCase()));
     if(!ranges?.length)return item;
     const geometry=entry.original, count=(geometry.index?.count??geometry.attributes.position.count)/3;
     const original=item.faces??Array.from({length:count},(_,face)=>face);
     const faces=original.filter(face=>!ranges.some(run=>face>=run.FirstFace&&face<run.FirstFace+run.Faces));
     if(faces.length===original.length)return item;
     return faces.length?{...item,faces}:null;
    };
    world.groups=world.groups.flatMap(group=>{
     const items=group.items.map(detach);
     if(items.every((item,index)=>item===group.items[index]))return [group];
     const remaining=items.filter(Boolean);
     return remaining.length>1?[{...group,items:remaining}]:[];
    });
   }
  });
  await prepareSelectionClassification();panels();
 });
}
function selectionObjects(items=selectionItems()){
 const ids=new Set(items.filter(item=>item.kind==='object').map(item=>item.id));
 return world.objects.filter(object=>ids.has(object.id));
}
function editableMembers(){
 if(!groupEdit)return null;
 if(groupEdit.linkedId)return new Set(view.linkedWorlds.get(groupEdit.linkedId)?.meshes.keys());
 const keys=new Set(groupEdit.items.filter(item=>item.kind==='meshPart').map(item=>item.key));
 const roots=groupEdit.items.filter(item=>item.kind==='object').map(item=>'object:'+item.id+':');
 for(const key of view.rockport.meshes.keys())if(roots.some(prefix=>key.startsWith(prefix)))keys.add(key);
 return keys;
}
function toggleGroupEdit(){
 if(groupEdit){selected=groupEdit.owner??null;groupEdit=null;}
 else if(selected){
  groupEdit={owner:selected,items:structuredClone(selectionItems())};
  selected=null;
 }
 cancel();panels();highlight();viewport.focus();
}
function groupEditControls(panel){
 panel.append(button(groupEdit?.linkedId?'ワールド内の編集を終了':'グループ編集を終了',toggleGroupEdit,'cmd'));
 selectionTools(panel);
}
const patchTransform=patch=>patch.matrix?new T.Matrix4().fromArray(patch.matrix):new T.Matrix4();
function selectedPatches(items=selectionItems()){
 const ids=new Set(items.filter(item=>item.kind==='groundPatch').map(item=>item.id));
 return world.groundPatches.filter(patch=>ids.has(patch.id));
}
function selectionCenter(items=selectionItems()){
 const box=new T.Box3();
 for(const object of selectionObjects(items))box.expandByPoint(new T.Vector3(...object.p));
 for(const patch of selectedPatches(items)){
  const matrix=patchTransform(patch);
  for(const [i,[x,z]] of patchOutline(patch).entries())
   box.expandByPoint(new T.Vector3(x,terrainAt(world,x,z,patch,patch.heights?.[i]),z).applyMatrix4(matrix));
 }
 for(const item of items.filter(item=>item.kind==='meshPart')){
  const vertices=view.meshEdges(item);
  for(const vertex of vertices)box.expandByPoint(new T.Vector3(...vertex));
  if(!vertices.length&&item.position)box.expandByPoint(new T.Vector3(...item.position));
 }
 return box.isEmpty()?null:box.getCenter(new T.Vector3()).toArray();
}
function setSelection(item,extend=false,individual=false){
 if(item?.kind==='multi'){
  if(!extend)selected=item;else for(const part of item.items)setSelection(part,true,true);
  return;
 }
 if(item?.kind==='road'&&selected?.id!==item.id)roadAnchor='a';
 if(!item){if(!extend)selected=null;return;}
 if(!extend){
  const group=!groupEdit&&!individual&&world.groups.find(group=>group.items.some(member=>selectionKey(member)===selectionKey(item)));
  selected=group?{kind:'group',id:group.id}:item;return;
 }
 const key=selectionKey(item),items=selectionItems();
 if(item.kind==='meshPart'){
  const same=items.filter(member=>member.kind==='meshPart'&&member.key===item.key&&member.instance===item.instance);
  if(same.length&&item.faces&&same.every(member=>member.faces)){
   const faces=new Set(same.flatMap(member=>member.faces)),remove=item.faces.every(face=>faces.has(face));
   for(const face of item.faces)if(remove)faces.delete(face);else faces.add(face);
   const next=items.filter(member=>!same.includes(member));
   if(faces.size)next.push({...item,faces:[...faces].sort((a,b)=>a-b)});
   selected=next.length>1?{kind:'multi',items:next}:next[0]??null;
   return;
  }
 }
 const already=items.some(member=>selectionKey(member)===key);
 const next=already?items.filter(member=>selectionKey(member)!==key):[...items,item];
 selected=next.length>1?{kind:'multi',items:next}:next[0]??null;
}
function extendBoxSelection(items){
 if(!items.length)return;
 const merged=new Map();
 for(const item of [...selectionItems(),...items]){
  if(item.kind!=='meshPart'){merged.set(selectionKey(item),item);continue;}
  const key='mesh:'+item.key+':'+(item.instance??''),prior=merged.get(key);
  if(!prior){merged.set(key,item);continue;}
  const faces=prior.faces&&item.faces?[...new Set([...prior.faces,...item.faces])].sort((a,b)=>a-b):null;
  merged.set(key,{...item,faces});
 }
 const next=[...merged.values()];
 selected=next.length>1?{kind:'multi',items:next}:next[0];
}
function createGroup(){
 const items=selectionItems().filter(item=>['meshPart','object'].includes(item.kind));
 if(!items.length)return;
 const group={id:uid(),name:'グループ '+(world.groups.length+1),items:structuredClone(items)};
 edit(()=>{world.groups.push(group);selected={kind:'group',id:group.id};});
}
const canDuplicate=()=>selectionItems().length>0&&selectionItems().every(item=>['meshPart','object','groundPatch'].includes(item.kind));
async function duplicateSelection(){
 if(!canDuplicate())return;
 const items=selectionItems(),objects=selectionObjects(items),patches=selectedPatches(items);
 const parents=new Set(objects.map(o=>o.id)),parts=new T.Group(),textures=[],materials=[];
 let model=null;
 try{
  for(const item of items.filter(i=>i.kind==='meshPart')){
   if(item.key.startsWith('object:')&&parents.has(item.key.split(':')[1]))continue;
   const entry=view.meshEntry(item.key);
   if(!entry)throw Error(t('選択メッシュが読み込まれていません。'));
   const copied=copyFaceGeometry(entry,item.faces);
   if(!copied.length)throw Error(t('選択メッシュに複製できる面がありません。'));
   for(const part of copied)parts.add(part);
   if(entry.external||!entry.mesh.userData.hash)continue;
   const original=copied.filter(part=>part.material===entry.material);
   if(!original.length)continue;
   const sample=await view.sampleMeshTexture(item.key);
   if(!sample)continue;
   const mat=entry.material.clone();materials.push(mat);
   const texture=await new T.TextureLoader().loadAsync(sample.data);textures.push(texture);
   texture.flipY=entry.material.map?.flipY??false;texture.colorSpace=T.SRGBColorSpace;
   texture.wrapS=entry.material.map?.wrapS??T.RepeatWrapping;texture.wrapT=entry.material.map?.wrapT??T.RepeatWrapping;
   mat.map=texture;mat.color.setHex(0xffffff);
   for(const part of original)part.material=mat;
  }
  if(parts.children.length){
   const id='mesh-'+uid(),data=await view.encodeModel(parts),position=await view.decodeModel(id,data,'glb');
   model={id,position,data};
  }
  edit(()=>{
   const copies=[];
   if(model){
    world.models={...world.models,[model.id]:{name:t('複製メッシュ'),format:'glb',data:model.data}};
    copies.push({kind:'object',id:place(world,model.id,model.position).id});
   }
   for(const object of objects){
    const copy={...structuredClone(object),id:uid()};world.objects.push(copy);
    const prefix='object:'+object.id+':',newPrefix='object:'+copy.id+':';
    for(const p of world.meshPatches.filter(p=>p.key.startsWith(prefix)))
     world.meshPatches.push({...structuredClone(p),key:newPrefix+p.key.slice(prefix.length)});
    copies.push({kind:'object',id:copy.id});
   }
   for(const patch of patches){
    const id=uid();world.groundPatches.push({...structuredClone(patch),id});
    for(const stroke of world.strokes.filter(s=>s.patch===patch.id))world.strokes.push({...structuredClone(stroke),patch:id});
    copies.push({kind:'groundPatch',id});
   }
   groupEdit=null;selected=copies.length===1?copies[0]:{kind:'multi',items:copies};
  });
 }finally{
  for(const part of parts.children)part.geometry.dispose();
  for(const mat of materials)mat.dispose();
  for(const texture of textures)texture.dispose();
 }
}
function transformSelection(translation=[0,0,0],angle=0,scaleFactor=1){
 const items=selectionItems(),center=selectionCenter(items);
 if(!center)return;
 const matrix=editTransform(center,translation,angle,scaleFactor);
 const angles=Array.isArray(angle)?angle:[0,angle,0];
 const spin=new T.Quaternion().setFromEuler(new T.Euler(...angles,'YXZ'));
 edit(()=>{
  for(const object of selectionObjects(items)){
   object.p=new T.Vector3(...object.p).applyMatrix4(matrix).toArray();
   const previous=new T.Quaternion().setFromEuler(new T.Euler(object.pitch??0,object.rotation,object.roll??0,'YXZ'));
   const euler=new T.Euler().setFromQuaternion(previous.premultiply(spin),'YXZ');
   object.pitch=euler.x;object.rotation=euler.y;object.roll=euler.z;object.scale*=scaleFactor;
  }
  for(const item of items.filter(item=>item.kind==='meshPart')){
   const entry=view.meshEntry(item.key);
   const movingObject=entry?.external&&selectionObjects(items).some(object=>item.key.startsWith('object:'+object.id+':'));
   if(movingObject)continue;
   const basis=entry&&(entry.external||view.meshWorld(item.key).linked)?entry.mesh.matrixWorld:null;
   const transform=basis?basis.clone().invert().multiply(matrix).multiply(basis):matrix;
   world.meshPatches.push({key:item.key,faces:item.faces,matrix:transform.toArray(),local:Boolean(basis)});
  }
  for(const patch of selectedPatches(items))patch.matrix=matrix.clone().multiply(patchTransform(patch)).toArray();
 });
}
function hideSelection(){
 const items=selectionItems();
 edit(()=>{
  for(const object of selectionObjects(items))object.hidden=true;
  for(const item of items.filter(item=>item.kind==='meshPart'))
   world.meshPatches.push({key:item.key,faces:item.faces,hidden:true});
  selected=null;
 });
}
function showHidden(){
 edit(()=>{
  for(const object of world.objects)delete object.hidden;
  world.meshPatches=world.meshPatches.filter(patch=>!patch.hidden);
 });
}
function frameSelection(){
 const center=selectionCenter();
 if(!center)return;
 view.focus.fromArray(center);view.span=Math.min(view.span,100);view.cameraUpdate();
}
function selectionTools(panel){
 panel.append(el('h2','オブジェクト・グループ'));
 if(view.rockport.session||view.linkedWorlds.size||Object.keys(world.models).length){
  const units=el('select');units.setAttribute('aria-label',t('選択単位'));
  for(const [key,label] of [['draw','元の描画範囲'],['model','単一モデル'],['connected','つながった面'],['face','1面']]){
   const option=el('option',label);option.value=key;units.append(option);
  }
  units.value=meshMode;units.onchange=()=>meshMode=units.value;row(panel,'選択単位',units);
 }
 if(world.groups.length){
  const chooser=el('select');chooser.setAttribute('aria-label',t('モデルグループ'));
  chooser.append(el('option','選択…'));
  for(const group of world.groups){const option=userText('option',group.name);option.value=group.id;chooser.append(option);}
  chooser.onchange=()=>{
   if(world.groups.some(group=>group.id===chooser.value)){
    selected={kind:'group',id:chooser.value};panels();highlight();
   }
  };
  row(panel,'グループ一覧',chooser);
 }
 if(world.objects.some(object=>object.hidden)||world.meshPatches.some(patch=>patch.hidden))
  panel.append(button('非表示をすべて戻す',showHidden,'cmd'));
}
function backdropSettings(panel){
 const apply=()=>{
  for(const source of [view.rockport,...view.linkedWorlds.values()])source.applyBackdropSides();
  view.invalidate();
 };
 toggle(panel,'裏面非表示',Boolean(view.backdropCull),value=>{view.backdropCull=value;apply();panels();});
 selectOption(panel,'表示面',view.backdropReverse?'back':'front',[['front','表面'],['back','裏面']],value=>{
  view.backdropReverse=value==='back';
  view.backdropCull=true;
  apply();panels();
 });
}
function selectedBackdropDraws(items){
 const ranges=[];
 for(const item of items){
  if(item.kind!=='meshPart')continue;
  const source=view.meshWorld(item.key),entry=source?.meshes.get(item.key);
  if(!entry||!entry.backdropOnly&&!entry.backdropDraws?.length)continue;
  const faces=item.faces?[...item.faces].sort((a,b)=>a-b):null;
  let i=0;
  const start=ranges.length;
  for(const draw of entry.backdropOnly?entry.draws??[]:entry.backdropDraws){
   while(faces&&i<faces.length&&faces[i]*3<draw.batchStart)i++;
   if(faces&&i===faces.length)break;
   if(!faces||faces[i]*3<draw.batchStart+draw.size)
    ranges.push({mesh:entry.mesh,draw,limits:source.policy?.distanceLimits(entry.mesh.userData.section,draw)});
  }
  if(entry.backdropOnly&&!entry.draws&&start===ranges.length)ranges.push({mesh:entry.mesh});
 }
 return ranges;
}
function inspectSelection(panel){
 const items=selectionItems(),group=selected.kind==='group'?world.groups.find(g=>g.id===selected.id):null;
 if(group){
  const name=el('input');name.value=group.name;name.maxLength=100;
  name.onchange=()=>{if(name.value.trim())edit(()=>group.name=name.value.trim());};
  row(panel,'グループ名',name);
  panel.append(button('グループ内を編集',toggleGroupEdit,'cmd'));
  panel.append(button('メンバーを個別選択',()=>{selected={kind:'multi',items:[...group.items]};panels();highlight();},'cmd'));
  panel.append(button('選択をメンバーに反映',()=>{moving={kind:'groupMembers',id:group.id};selected={kind:'multi',items:[...group.items]};panels();},'cmd'));
  panel.append(button('グループを解除',()=>edit(()=>{world.groups=world.groups.filter(g=>g.id!==group.id);selected=null;}),'cmd'));
 } else panel.append(el('h2',selected.singleModel?'単一モデル選択':items.length===1?'メッシュ選択':items.length+' 件を選択'));
 const ranges=selectedBackdropDraws(items);
 if(ranges.length){
  backdropSettings(panel);
  toggle(panel,'ゲーム内の遠景表示範囲',Boolean(view.backdropRange),value=>{view.backdropRange=value;panels();highlight();});
  if(view.backdropRange){
   const limits=ranges.filter(item=>item.limits).map(({limits})=>limits);
   const summaries=new Set(limits.map(({min,max})=>max===null?
    t('{0} m 以上（距離上限なし）',min):t('{0}–{1} m',min,max)));
   if(summaries.size)panel.append(userText('p',[...summaries].join(' / ')),
    el('p','橙は最小距離、水色は最大距離。実際の表示は区画と視点にも依存します。'));
   if(limits.length<ranges.length)panel.append(el('p','この遠景のゲーム内表示距離は取得できません。'));
  }
 }
 if(moving?.kind==='groupMembers')panel.append(button('メンバー編集を確定',()=>{
  const g=world.groups.find(group=>group.id===moving.id);const values=structuredClone(selectionItems());moving=null;
  edit(()=>{g.items=values;selected={kind:'group',id:g.id};});
 },'cmd'));
 const center=selectionCenter(items);
 if(center){
  gizmoButtons(panel);
  ['X','高さ','Z'].forEach((label,axis)=>number(panel,'中心 '+label,center[axis].toFixed(2),-100000,100000,.5,v=>
   transformSelection(center.map((value,i)=>axis===i?v-value:0))));
  ['X','Y','Z'].forEach((label,axis)=>number(panel,'回転 '+label+' °',0,-360,360,5,v=>
   transformSelection(undefined,[0,1,2].map(index=>index===axis?v*Math.PI/180:0))));
  number(panel,'倍率を掛ける',1,.05,12,.1,v=>transformSelection(undefined,0,v));
 }
 panel.append(button('移動',()=>{moving={kind:'selectionMove'};hint();},'cmd'),button('選択へ寄る',frameSelection,'cmd'));
 if(!group)panel.append(button('グループを作成',createGroup,'cmd'));
 panel.append(button('エディタ内非表示',hideSelection,'cmd'),button('選択を削除',removeSelected,'cmd'));
 if(items.some(item=>item.kind==='meshPart')){
  panel.append(button('選択面に接触判定を付ける',()=>edit(()=>{
   for(const target of items.filter(item=>item.kind==='meshPart')){
    if(!world.contactBindings.some(binding=>selectionKey(binding.target)===selectionKey(target)))
     world.contactBindings.push({id:uid(),target:structuredClone(target),kind:'floor',surface:'ground'});
   }
  }),'cmd'));
  const roofKeys=items.filter(item=>item.kind==='meshPart').map(item=>item.key);
  const marked=roofKeys.every(key=>world.tunnelRoofs.includes(key));
  panel.append(button(marked?'トンネル天井の指定を解除':'トンネル天井に指定',()=>edit(()=>{
   world.tunnelRoofs=marked?world.tunnelRoofs.filter(key=>!roofKeys.includes(key)):
    [...new Set([...world.tunnelRoofs,...roofKeys])];
  }),'cmd'));
  panel.append(button('面のテクスチャ…',()=>showMaterials(null,items.filter(item=>item.kind==='meshPart')),'cmd'));
  const axes=el('select');axes.setAttribute('aria-label',t('切断軸'));
  for(const [id,label] of ['X','Y','Z'].entries()){const option=el('option',label);option.value=id;axes.append(option);}
  axes.value=plane.axis;axes.onchange=()=>plane.axis=+axes.value;row(panel,'切断軸',axes);
  number(panel,'切断座標',plane.distance,-100000,100000,.25,v=>plane.distance=v);
  toggle(panel,'正側を残す',plane.keep>0,v=>plane.keep=v?1:-1);
  panel.append(button('中心を切断座標に',()=>{if(center){plane.distance=+center[plane.axis].toFixed(2);panels();}},'cmd'));
  panel.append(button('切断面をプレビュー',()=>{
   if(!center)return;
   highlight();
   const corners=[[-30,-30],[-30,30],[30,30],[30,-30]].map(([a,b])=>
    center.map((v,k)=>k===plane.axis?plane.distance:v+(k===(plane.axis+1)%3?a:b)));
   view.line([...corners,corners[0]],'#f1af69');
  },'cmd'),button('平面でカット',()=>{
   edit(()=>{for(const item of items.filter(item=>item.kind==='meshPart')){
    let cut={...plane};
    const source=view.meshWorld(item.key);
    if(source?.linked){
     const mesh=source.meshes.get(item.key)?.mesh;
     if(!mesh)continue;
     mesh.updateWorldMatrix(true,false);
     const normal=new T.Vector3().setComponent(plane.axis,plane.keep);
     const local=new T.Plane(normal,-plane.distance*plane.keep).applyMatrix4(mesh.matrixWorld.clone().invert());
     cut={normal:local.normal.toArray(),constant:local.constant};
    }
    world.meshPatches.push({key:item.key,faces:item.faces,cut});
   }});
  },'cmd'));
 }
}
function classificationControl(parent){
 const owner=selected;
 if(!selectionItems().some(item=>item.kind==='meshPart'||item.kind==='object'))return;
 const fields=el('div');fields.hidden=true;
 const toggle=button('分類',()=>task(async()=>{
  if(!fields.hidden){fields.hidden=true;toggle.setAttribute('aria-expanded','false');return;}
  await prepareSelectionClassification();
  if(selected!==owner||!fields.isConnected)return;
  fields.replaceChildren();
  fields.hidden=false;toggle.setAttribute('aria-expanded','true');
  if(!canSetSelectionLayerOverride()){
   fields.append(el('p','単一モデルの面を選択してください。','info'));return;
  }
  const modelName=userText('small',selectionClassification.name);modelName.style.overflowWrap='anywhere';fields.append(modelName);
  const selector=el('select'),current=selectionLayerOverride();
  const prompt=el('option','分類を選択');prompt.value='';prompt.disabled=true;selector.append(prompt);
  for(const [id,label] of layerDefs)if(objectTypeLayers.has(id)){
   const option=userText('option',(id===current?'✓ ':'')+t(label));option.value=id;selector.append(option);
  }
  const automatic=el('option','自動判定に戻す');automatic.value='auto';selector.append(automatic);
  selector.value=objectTypeLayers.has(current)?current:'';
  selector.onchange=async()=>{
   if(busy||selected!==owner||!canSetSelectionLayerOverride())return;
   await setSelectionLayerOverride(selector.value==='auto'?null:selector.value);
  };
  row(fields,'オブジェクトの種類',selector);
  fields.append(el('p','全ゲームの同名モデルと共通分類データベースに反映します。','info'));selector.focus();
 }),'cmd');
 toggle.disabled=!['meshPart','object','multi'].includes(owner.kind);
 toggle.setAttribute('aria-expanded','false');
 parent.append(toggle,fields);
}
function roadWallOptions(parent,r){
 const walls=roadWalls(r),details=el('details','','road-wall-options');
 details.open=roadWallsOpen??(walls.left||walls.right);
 details.ontoggle=()=>{if(details.isConnected)roadWallsOpen=details.open;};
 details.append(el('summary','壁の設定'));parent.append(details);
 toggle(details,'左壁を設置',walls.left,v=>edit(()=>r.wallLeft=v));
 toggle(details,'右壁を設置',walls.right,v=>edit(()=>r.wallRight=v));
 selectOption(details,'壁の形状',walls.style,roadWallStyles,v=>edit(()=>r.wallStyle=v));
 number(details,'壁の高さ m',walls.height,0,30,.05,v=>edit(()=>r.wallHeight=v));
 if(walls.style==='flat'||profiles[r.type]?.[3]==='tunnel'&&walls.style!=='collision')
  number(details,'壁の厚み m',r.wallThickness??0,0,20,.05,v=>edit(()=>r.wallThickness=v));
 if(walls.style!=='model')return;
 const projectModels=Object.entries(world.models).filter(([,asset])=>asset.format!=='assembly');
 selectOption(details,'壁のモデル',r.wallModel??'barrier',
  [['barrier','バリケード'],['masonryWall','組積壁'],...projectModels.map(([id,asset])=>[id,asset.name])],v=>edit(()=>r.wallModel=v));
 number(details,'壁モデルの間隔 m',walls.spacing,.5,500,.1,v=>edit(()=>r.wallModelSpacing=v));
 number(details,'壁モデルの回転 °',walls.turn,-360,360,1,v=>edit(()=>r.wallModelTurn=v));
 const united=view.rockport.session?.united&&games.some(item=>item.id==='world-united');
 const game=united?'world-united':lightingGame();
 if(game==='editor')return;
 details.append(button('ゲームの壁モデルを表示',()=>task(async()=>{
  if(!gameLibraries.has(game))gameLibraries.set(game,await host('gameAssets',game));
  wallCatalogueGame=game;panels();
 }),'cmd'));
 if(wallCatalogueGame!==game)return;
 const library=gameLibraries.get(game),assets=library.assets.filter(asset=>/wall|barrier|rail|fence|guard|concrete/i.test(asset.name));
 if(!assets.length){details.append(el('small','このゲームで使用できる壁モデルがありません'));return;}
 selectOption(details,'ゲームの壁モデル','',[['','選択…'],...assets.map(asset=>[String(asset.hash),asset.name])],value=>task(async()=>{
  const asset=assets.find(a=>String(a.hash)===value),id='game-'+game+'-'+value,current=world;
  if(!asset)return;
  let data;
  if(!world.models[id]){
   const mesh=await loadGameAsset(host,library.token,asset.hash);
   try{data=await view.encodeModel(mesh);await view.decodeModel(id,data);}
   finally{disposeGameAsset(mesh);}
  }
  if(world!==current||!world.roads.includes(r))return;
  edit(()=>{
   if(data)world.models={...world.models,[id]:{name:asset.name,format:'glb',category:asset.category,game,data}};
   r.wallModel=id;
  });
 }));
}
function nodeRoadOptions(parent,r,end){
 const arms=roadNodeArms(world,r,end);
 const heading=arms[0].heading+(arms[0].end==='b'?Math.PI:0);
 const aligned=Math.cos(roadHeading(world,r,end)-heading)>=0;
 const nodeValues=roadNodeOverrides(r,end),section=roadSection(r,end==='a'?0:1);
 const backward=aligned?'backward':'forward',forward=aligned?'forward':'backward';
 const offset=section.lanes-section.backward;
 const fields=[
  ['width','ノードの車道全幅 m',section.width+section.median,1,160,.1],
  ['forward','ノードの順方向車線数',aligned?offset:section.backward,0,7,1,forward],
  ['backward','ノードの逆方向車線数',aligned?section.backward:offset,0,7,1,backward],
  ['median','ノードの中央分離帯幅 m',section.median,0,60,.1],
  ['walk','ノードの歩道幅 m',Math.max(section.walkLeft,section.walkRight),0,30,.1],
  ['clearance','ノードのトンネル高さ m',section.clearance,3.5,30,.1]
 ];
 const update=changes=>{
  if(setRoadNodeSection(world,r,end,changes,remember))changed();
  else{notify('順方向と逆方向の車線数を両方 0 にはできません。');panels();}
 };
 parent.append(el('h3','ノード間スムーズ変化','section-heading'));
 if(arms.length>=3){
  const routes=arms.map((arm,i)=>[arm.road.id,t('道路')+' '+(i+1)]);
  selectOption(parent,'断面を変更する分岐',r.id,routes,id=>{
   const branch=arms.find(arm=>arm.road.id===id);
   selected={kind:'road',id,roadT:branch.end==='a'?0:1};roadAnchor=branch.end;panels();highlight();
  });
 }
 for(const [key,label,value,min,max,step,stored=key] of fields){
  const display=Number(value.toFixed(2));
  number(parent,label,nodeValues[stored]==null?'':Number(nodeValues[stored].toFixed(2)),min,max,step,
   next=>update({[key]:next==null||step!==1?next:Math.round(next)}),String(display));
 }
 parent.append(el('small','空欄は道路設定。変更は隣のノードまで補間されます。','node-section-hint'));
 if(fields.some(([key,,,,,stored=key])=>nodeValues[stored]!=null))
  parent.append(button('ノード断面を道路設定に戻す',()=>update(Object.fromEntries(fields.map(([key])=>[key,null]))),'cmd'));
}
function inspect(parent){
 const s=selected;
 if(canDuplicate())parent.append(button('その場で複製',()=>task(duplicateSelection),'cmd','その場で複製 (Ctrl+D)'));
 classificationControl(parent);
 if(s.kind==='groundPatch'){
  parent.append(el('h2','造成地形メッシュ'));gizmoButtons(parent);
  const center=selectionCenter();
  if(center)['X','高さ','Z'].forEach((label,i)=>number(parent,label,center[i].toFixed(2),-100000,100000,.25,v=>
   transformSelection(center.map((x,k)=>k===i?v-x:0))));
  number(parent,'回転 Y °',0,-360,360,5,v=>transformSelection(undefined,v*Math.PI/180));
  parent.append(button('選択へ寄る',frameSelection,'cmd'),button('地面を削除',removeSelected,'cmd'));return;
 }
 if(s.kind==='junction'){junctionPanel(parent);return;}
 if(['meshPart','multi','group'].includes(s.kind)){inspectSelection(parent);return;}
 if(s.kind==='native'){
  const i=s.id,p=view.nativePoint(i);parent.append(el('h2','経路ノード #'+i));
  const min=native.speeds.length?-4096:-100000,max=native.speeds.length?4095.875:100000;
  ['X','高さ','Z'].forEach((name,k)=>number(parent,name,p[k].toFixed(2),k===1?min:-100000,k===1?max:100000,.125,v=>
   moveCarpNode(i,p.map((value,index)=>index===k?v:value))));
  if(native.speeds.length){
   number(parent,'速度値 0 (raw)',world.nativeEdits[i]??native.speeds[i],0,255,1,v=>edit(()=>world.nativeEdits[i]=Math.round(v)));
   const flags=routeFlags(world,native,i);
   for(const [label,bit] of [['一般車・順方向',25],['一般車・逆方向',26],['GPS・順方向',11],['GPS・逆方向',18],['レースAI・順方向',27],['レースAI・逆方向',28]])
    toggle(parent,label,Boolean(flags&(1<<bit)),on=>edit(()=>world.routePermissions[i]=((routeFlags(world,native,i)&~(1<<bit))|(on?1<<bit:0))>>>0));
   for(const [,destination,,direction,type] of native.routeSplices.filter(link=>link[0]===i))
    parent.append(button('接続先 #'+destination+' '+(direction>0?'→':'←')+(type===7?' · 通行不可':''),()=>{
     selected={kind:'native',id:destination};panels();highlight();
    },'cmd'));
  }
  else carpProfile(parent,'車線プロファイル',world.carpProfiles[i]??native.nodeProfiles[i]??-1,v=>edit(()=>{if(v<0)delete world.carpProfiles[i];else world.carpProfiles[i]=v;}));
  return;
 }
 if(s.kind==='path'){
  const path=world.paths[s.id];parent.append(el('h2','CARP 下書き · '+path.length+' 点'),button('削除',removeSelected,'cmd'));return;
 }
 if(s.kind==='object'){
  const o=world.objects.find(o=>o.id===s.id);if(!o)return;
  parent.append(el('h2',labelOf(o.type)));
  if(view.custom.has(o.type))parent.append(button('グループ内を編集',toggleGroupEdit,'cmd'));
  gizmoButtons(parent);
  ['X','高さ','Z'].forEach((label,k)=>number(parent,label,o.p[k].toFixed(2),-100000,100000,.5,v=>edit(()=>o.p[k]=v)));
  number(parent,'回転 °',Math.round(o.rotation*180/Math.PI),-360,360,5,v=>edit(()=>o.rotation=v*Math.PI/180));
  number(parent,'傾き X °',Math.round((o.pitch??0)*180/Math.PI),-360,360,5,v=>edit(()=>o.pitch=v*Math.PI/180));
  number(parent,'傾き Z °',Math.round((o.roll??0)*180/Math.PI),-360,360,5,v=>edit(()=>o.roll=v*Math.PI/180));
  number(parent,'倍率',o.scale,0.05,50,.1,v=>edit(()=>o.scale=v));
  parent.append(button('移動',()=>{moving={kind:'object',id:o.id};hint();},'cmd'),button('グループを作成',createGroup,'cmd'),
   button('エディタ内非表示',hideSelection,'cmd'),button('削除',removeSelected,'cmd'));
  if(world.models[o.type]?.format==='assembly'&&world.models[o.type].data.startsWith('ug2-'))
   parent.append(button('MW アセンブリ出力…',()=>task(async()=>{
    const file=await host('exportAssembly',{assembly:world.models[o.type].data,position:o.p,
     rotation:o.rotation,pitch:o.pitch??0,roll:o.roll??0,scale:o.scale});
    if(file)notify(file+' を出力しました');
   }),'cmd'));
 } else {
  const r=world.roads.find(r=>r.id===s.id);if(!r)return;
  const fence=profiles[r.type]?.[3]==='fence',dims=roadSectionDefaults(r),walk=Math.max(dims.walkLeft,dims.walkRight,r.walkWidth??0);
  parent.append(el('h2','道路の編集'));
  gizmoButtons(parent,!fence&&isEndpoint(roadAnchor));
  parent.append(button('面のテクスチャ…',()=>showMaterials(r),'cmd'));
  for(const [key,label] of [['a','始点'],['b','終点'],['c1','制御点 1'],['c2','制御点 2']]){
   const b=button(label,()=>{chooseRoadAnchor(key);panels();highlight();viewport.focus();},'cmd'+(roadAnchor===key?' on':''));
   b.setAttribute('aria-pressed',String(roadAnchor===key));parent.append(b);
  }
  if(!fence&&isEndpoint(roadAnchor))nodeRoadOptions(parent,r,roadAnchor);
  if(!fence)roadWallOptions(parent,r);
  const profile=el('details','','road-profile-options');
  profile.open=fence||segmentProfileOpen;
  profile.ontoggle=()=>{if(profile.isConnected&&!fence)segmentProfileOpen=profile.open;};
  profile.append(el('summary','道路区間の標準設定'));parent.append(profile);
  const updateLaneDefaults=changes=>{
   const candidate={...r,...changes};
   if([0,1].some(at=>roadSection(candidate,at).lanes<1)){
    notify('順方向と逆方向の車線数を両方 0 にはできません。');panels();return;
   }
   edit(()=>Object.assign(r,changes));
  };
  number(profile,'車線数',r.lanes,1,16,1,v=>updateLaneDefaults({lanes:Math.round(v),backward:undefined,forward:undefined}));
  number(profile,'逆方向の車線',backwardLanes(r),0,r.lanes,1,v=>updateLaneDefaults({backward:Math.round(v),forward:r.lanes-Math.round(v)}));
  number(profile,'車線幅 m',r.laneWidth,1,20,.1,v=>edit(()=>r.laneWidth=v));
  const total=el('output',(r.lanes*r.laneWidth+dims.median).toFixed(2)+' m');row(profile,'標準の車道幅',total);
  number(profile,'歩道幅 m',walk,0,20,.1,v=>edit(()=>r.walkWidth=v));
  number(profile,'側道幅 m',dims.side,0,18,.1,v=>edit(()=>r.sideWidth=v));
  if(!fence){
   toggle(profile,'左歩道を表示',r.walkLeft!==false,v=>edit(()=>r.walkLeft=v));
   toggle(profile,'右歩道を表示',r.walkRight!==false,v=>edit(()=>r.walkRight=v));
   number(profile,'縁石の高さ m',dims.walkHeight,0,2,.01,v=>edit(()=>r.walkHeight=v));
  }
  profile.append(button('道路の進行方向を反転',()=>edit(()=>reverseRoad(r)),'cmd'));
  toggle(profile,'区画線',roadMarkings(r),v=>edit(()=>{r.markings=v;if(r.materials?.road)r.materialMarkings=v;}));
  if(!fence){
   number(profile,'すり付け長 m',r.taperLength??60,5,500,1,v=>edit(()=>r.taperLength=v));
   const paint=lanePaintOptions(world,r);
   const auto=paint.nativeRoad||paint.nativeCenter;
   const centerOptions=[['none','なし'],['solid','実線'],['double','二重線'],['dashed','破線']];
   if(auto)centerOptions.unshift(['auto','ゲームのテクスチャに合わせる']);
   const center=auto&&r.centerLineEnabled==null&&!r.materials?.centerLine?(r.centerLine==='none'?'none':'auto'):roadCenterLine(r);
   selectOption(profile,'センターラインの形状',center,centerOptions,v=>edit(()=>setCenterLine(r,v)));
   if(paint.marking!=='none')number(profile,'センターラインの幅 m',r.centerLineWidth??(r.centerLine==='double'?.126:.166),.03,2,.01,v=>edit(()=>r.centerLineWidth=v));
   selectOption(profile,'中央分離帯',r.medianType??'none',medianTypes,v=>edit(()=>r.medianType=v));
   if(dims.median){
    number(profile,'分離帯の幅 m',dims.median,.3,60,.1,v=>edit(()=>r.medianWidth=v));
    const minHeight=r.medianType==='barrier'?.3:0;
    if(r.medianType!=='zebra')number(profile,'分離帯の高さ m',Math.max(minHeight,r.medianHeight??.2),minHeight,3,.05,v=>edit(()=>r.medianHeight=v));
   }
   selectOption(profile,'道路のバンク',r.bankMode??'off',bankModes,v=>edit(()=>r.bankMode=v));
   if(r.bankMode==='fixed')number(profile,'固定バンク角 °',r.bankAngle??6,-45,45,.5,v=>edit(()=>r.bankAngle=v));
   if(r.bankMode==='auto'){
    number(profile,'設計速度 km/h',r.designSpeed??120,0,400,5,v=>edit(()=>r.designSpeed=v));
    number(profile,'最大バンク角 °',r.bankMax??10,0,45,.5,v=>edit(()=>r.bankMax=v));
   }
  }
  if(!fence){
   if(isEndpoint(roadAnchor)){
    const heading=roadHeading(world,r,roadAnchor),bank=r[roadAnchor==='a'?'bankStart':'bankEnd'];
    parent.append(button('ここから延長',extendSelectedRoad,'cmd','ここから延長 (Ctrl+Shift+R)'));
    number(parent,'ノードの方位 °',Number((heading*180/Math.PI).toFixed(2)),-180,180,.1,
     v=>commitRoadRotation(r,roadAnchor,v*Math.PI/180-heading));
    const pitch=roadPitch(world,r,roadAnchor);
    number(parent,'ノードの縦勾配 °',Number(T.MathUtils.radToDeg(pitch).toFixed(2)),-80,80,.1,
     v=>commitRoadGeometry(pitchedRoadState(r,roadAnchor,T.MathUtils.degToRad(v)-pitch)));
    number(parent,'ノードのバンク角 °',bank??0,-45,45,.5,v=>edit(()=>setNodeBank(world,r,roadAnchor,v)));
    if(bank!=null)parent.append(button('ノードのバンク指定を解除',()=>edit(()=>setNodeBank(world,r,roadAnchor,null)),'cmd'));
   }
   const insert=t=>edit(()=>{
    split(world,r,t);const next=world.roads.at(-1);
    selected={kind:'road',id:next.id};roadAnchor='a';
   });
   parent.append(button('中央にノードを追加',()=>insert(.5),'cmd'));
   if(s.roadT>.015&&s.roadT<.985)parent.append(button('クリック位置で道路を分割',()=>insert(s.roadT),'cmd'));
   if(!isEndpoint(roadAnchor)){
   const t=({a:0,c1:1/3,c2:2/3,b:1})[roadAnchor],section=roadSection(r,t);
   const laneCount=Math.max(1,Math.round(section.lanes));
   const updateSection=changes=>edit(()=>{
    const existing=r.sections?.find(s=>Math.abs(s.at-t)<1e-7);
    setRoadSection(r,t,{lanes:laneCount,width:section.width,...existing,...changes});
   });
   parent.append(el('h3','選択ハンドルの断面','section-heading'));
   number(parent,'断面の車線数',laneCount,1,32,1,v=>{
    const lanes=Math.round(v),existing=r.sections?.find(s=>s.at===t);
    updateSection({lanes,width:section.width/section.lanes*lanes,backward:existing?.backward==null?undefined:Math.min(lanes,existing.backward)});
   });
   number(parent,'断面の車道幅 m',Number(section.width.toFixed(2)),.25,384,.1,
    v=>updateSection({width:v}));
   const details=el('details'),advanced=[
    ['backward','断面の逆方向車線数',0,laneCount,1],
    ['shift','断面の横ずれ m',-100,100,.1],
    ['walkLeft','断面の左歩道幅 m',0,20,.1],['walkRight','断面の右歩道幅 m',0,20,.1],
    ['walkHeight','断面の縁石高 m',0,2,.05],['side','断面の側道幅 m',0,18,.1],
    ['wallHeightL','断面の左壁高 m',0,30,.05],['wallHeightR','断面の右壁高 m',0,30,.05]
   ];
   if(r.medianType&&r.medianType!=='none'){
    advanced.push(['median','断面の分離帯幅 m',0,60,.1]);
    if(r.medianType!=='zebra')advanced.push(['medianHeight','断面の分離帯高 m',0,3,.05]);
   }
   if(profiles[r.type]?.[3]==='tunnel')advanced.push(['clearance','断面のトンネル高さ m',.5,30,.1]);
   details.append(el('summary','断面の詳細設定'));
   details.open=Boolean(r.sections?.some(s=>s.at===t&&advanced.some(([key])=>s[key]!=null)));
   for(const [key,label,min,max,step] of advanced)
    number(details,label,Number(section[key].toFixed(2)),min,max,step,v=>updateSection({[key]:key==='backward'?Math.round(v):v}));
   parent.append(details);
   if(r.sections?.some(s=>Math.abs(s.at-t)<1e-7))
    parent.append(button('断面の指定を解除',()=>edit(()=>r.sections=r.sections.filter(s=>Math.abs(s.at-t)>1e-7)),'cmd'));
   }
  }
  parent.append(button('削除',removeSelected,'cmd'));
 }
 parent.append(button('選択を GLB 出力',()=>exportScene(s),'cmd'),button('W2C 出力…',()=>$('#page-export').showModal(),'cmd'));
}
function labelOf(id){return Object.values(catalog).flat().find(a=>a[0]===id)?.[1]??world.models[id]?.name??id;}
function gameSettings(panel){
 const section=el('section','','game-settings');
 section.append(el('h3','読み込むゲーム'));
 for(const game of games){
  const row=el('div','','game-row'),label=el('div',game.name);
  const status=el('small',game.path?(game.assets?'ワールド・アセット':'ワールド')+(game.registered?' · 登録済み':' · 検出済み'):'場所を指定してください');
  status.title=game.path??'';label.append(status);
  const register=button(game.path?'場所を変更':'登録…',()=>task(async()=>{
   const list=await host('registerGame',game.id);if(!list)return;
   await refreshAssemblies();
   games=list;gameLibraries.delete(game.id);if(assetSource===game.id)assetSource='';if(projectLayers)await refreshLayerWorld();panels();
  }));
  register.setAttribute('aria-label',t('{0} の場所を指定',game.name));
  const open=button('開く',()=>openProject('openGame',game.id));open.disabled=!game.path;
  open.setAttribute('aria-label',t('{0} を開く',game.name));
  row.append(label,register,open);section.append(row);
 }
 panel.append(section);
}
const personalAssetSource='personal-assets';
async function refreshPersonalAssets(){
 gameLibraries.set(personalAssetSource,{assets:await host('personalAssets')});
 panels();
}
function gameAssetCards(library,list,category){
 if(!['buildings','props','trees'].includes(category))return false;
 const options=el('div','','settings game-assets'),sources=el('select');
 sources.setAttribute('aria-label',t('アセットの出典'));
 for(const [id,name] of [['','内蔵・配置用モデル'],[personalAssetSource,'個人アセット'],...games.filter(game=>game.assets&&game.path).map(game=>[game.id,game.name])]){
  const option=el('option',name);option.value=id;sources.append(option);
 }
 sources.value=assetSource;
 sources.onchange=()=>{
  assetSource=sources.value;assetPage=0;assetSearch='';
  if(assetSource===personalAssetSource){panels();task(refreshPersonalAssets);return;}
  if(!assetSource||gameLibraries.has(assetSource)){panels();return;}
  const id=assetSource;panels();
  task(async()=>{
   try{gameLibraries.set(id,await host('gameAssets',id));}
   catch(error){assetSource='';throw error;}
   finally{panels();}
  });
 };
 options.append(sources);library.append(options);
 if(!assetSource)return false;
 const personal=assetSource===personalAssetSource;
 if(personal)options.append(button('再読み込み',()=>task(refreshPersonalAssets)));
 const catalog=gameLibraries.get(assetSource);
 if(!catalog){options.append(el('small',personal?'個人アセットの一覧を読み込み中':'ゲームのモデル一覧を読み込み中'));return true;}
 const candidates=catalog.assets.filter(asset=>(personal||asset.category===category)&&asset.name.toLowerCase().includes(assetSearch.toLowerCase()));
 const matches=filterAssetCards(library,list,category,candidates,asset=>assetCategory(category,'',asset.name));
 const pages=Math.max(1,Math.ceil(matches.length/assetPerPage));
 assetPage=Math.min(assetPage,pages-1);
 const search=el('input');search.type='search';search.value=assetSearch;search.placeholder=t('モデル名で検索');
 search.setAttribute('aria-label',t('モデル名で検索'));
 search.oninput=()=>{
  assetSearch=search.value;assetPage=0;panels();
  const input=drawer.querySelector('input[type=search]');input?.focus();
 };
 for(const [label,delta] of [['‹',-1],['›',1]]){
  const arrow=button(label,()=>{assetPage+=delta;panels();},'',delta<0?'前のページ':'次のページ');
  arrow.disabled=assetPage+delta<0||assetPage+delta>=pages;options.append(arrow);
 }
 options.append(el('span',(assetPage+1)+' / '+pages),search);
 library.querySelector('.head small').textContent=t('{0} 種類',numberText(matches.length));
 if(!matches.length)list.append(el('p','該当するモデルがありません','info'));
 const game=assetSource;
 const cards=matches.slice(assetPage*assetPerPage,(assetPage+1)*assetPerPage).map(asset=>{
  const id=personal?'personal-'+encodeURIComponent(asset.id):'game-'+game+'-'+asset.hash;
  const card=button('',()=>task(async()=>{
   if(!world.models[id]&&personal){
    const source=await host('personalAsset',asset.id);
    const data=await decodePersonalAsset(source,mesh=>view.encodeModel(mesh));
    await view.decodeModel(id,data,'glb');
    chosen[tab]=id;cancel();
    edit(()=>world.models={...world.models,[id]:{name:asset.name,format:'glb',category,data}});
   }else if(!world.models[id]){
    const mesh=await loadGameAsset(host,catalog.token,asset.hash);
    try{
     const data=await view.encodeModel(mesh);
     await view.decodeModel(id,data);
     chosen[tab]=id;cancel();
     edit(()=>world.models={...world.models,[id]:{name:asset.name,format:'glb',category,game,data}});
    }finally{disposeGameAsset(mesh);}
   }else{chosen[tab]=id;cancel();panels();}
   notify(asset.name+' を地面に配置できます');
   viewport.focus();
  }),'card'+(active()===id?' chosen':''),personal?asset.id:asset.name);
  card.dataset.asset=id;
  if(personal){
   card.append(icon('box'),userText('strong',asset.name),userText('small',asset.id));list.append(card);
   return null;
  }
  const img=el('img');img.alt='';
  card.append(img,userText('strong',asset.name),el('small',games.find(entry=>entry.id===game).name));list.append(card);
  return {img,card,asset,id};
 });
 if(personal)return true;
 const pending=[],lookup=new Map(cards.map(card=>[card.img,card]));let loading=false;
 const load=async()=>{
  if(loading)return;loading=true;
  while(pending.length){
   const {img,card,asset,id}=pending.shift();
   if(!img.isConnected)break;
   const key=catalog.token+':'+id;
   try{
    if(!gameThumbs.has(key)){
     const mesh=await loadGameAsset(host,catalog.token,asset.hash,true);
     try{gameThumbs.set(key,thumbnail(key,mesh));}finally{disposeGameAsset(mesh);}
     if(gameThumbs.size>192)gameThumbs.delete(gameThumbs.keys().next().value);
    }
    img.src=gameThumbs.get(key);
   }catch{card.disabled=true;card.querySelector('small').textContent=t('モデルを読めません');}
  }
  loading=false;
 };
 const observer=new IntersectionObserver(entries=>{
  for(const entry of entries){
   if(entry.isIntersecting){observer.unobserve(entry.target);pending.push(lookup.get(entry.target));}
   else if(!entry.target.isConnected)observer.unobserve(entry.target);
  }
  load();
 },{root:list,rootMargin:'70px'});
 for(const card of cards)observer.observe(card.img);
 return true;
}
function filterAssetCards(library,list,group,items,bucket){
 if(!['buildings','props'].includes(group))return items;
 const key=(assetSource||'builtin')+':'+group;
 const categories=assetCategories(group,items.map(bucket)),current=assetFilters.get(key)??'すべて';
 const index=Math.max(0,categories.indexOf(current));
 const activate=i=>{
  if(i<0||i>=categories.length||i===index)return;
  assetSwipe=Math.sign(i-index);assetFilters.set(key,categories[i]);assetPage=0;panels();
  drawer.querySelector('.asset-filters [aria-selected="true"]')?.focus({preventScroll:true});
 };
 const bar=el('div','','asset-filters');bar.setAttribute('role','tablist');
 bar.setAttribute('aria-label',t('アセットの分類'));
 categories.forEach((name,i)=>{
  const t=button(name,()=>activate(i));t.setAttribute('role','tab');
  t.setAttribute('aria-selected',String(i===index));t.tabIndex=i===index?0:-1;
  t.onkeydown=e=>{
   if(e.key!=='ArrowLeft'&&e.key!=='ArrowRight')return;
   e.preventDefault();e.stopPropagation();activate(index+(e.key==='ArrowLeft'?-1:1));
  };
  bar.append(t);
 });
 library.append(bar);
 list.classList.add('swipe-assets');
 list.setAttribute('role','tabpanel');
 list.setAttribute('aria-label',t(categories[index]));
 let pointer=null,consumeClick=false;
 list.addEventListener('pointerdown',e=>{
  if(e.button!==0||busy)return;
  consumeClick=false;
  pointer={id:e.pointerId,x:e.clientX,y:e.clientY,sliding:false};
 });
 list.addEventListener('pointermove',e=>{
  if(pointer?.id!==e.pointerId)return;
  const dx=e.clientX-pointer.x,dy=e.clientY-pointer.y;
  if(!pointer.sliding&&Math.abs(dy)>16&&Math.abs(dy)>Math.abs(dx)){pointer=null;return;}
  if(!pointer.sliding&&Math.abs(dx)<14)return;
  if(!pointer.sliding){pointer.sliding=true;list.setPointerCapture(e.pointerId);}
  list.style.setProperty('--asset-swipe',Math.max(-70,Math.min(70,dx*.2))+'px');
 });
 list.addEventListener('pointerup',e=>{
  if(pointer?.id!==e.pointerId)return;
  const distance=e.clientX-pointer.x;
  consumeClick=pointer.sliding;pointer=null;list.style.removeProperty('--asset-swipe');
  if(consumeClick&&Math.abs(distance)>=46)activate(index+(distance<0?1:-1));
 });
 list.addEventListener('pointercancel',()=>{pointer=null;list.style.removeProperty('--asset-swipe');});
 list.addEventListener('click',e=>{if(consumeClick){consumeClick=false;e.preventDefault();e.stopPropagation();}},true);
 if(assetSwipe&&!reducedMotion.matches)
  list.animate([{translate:assetSwipe*65+'px 0',opacity:.45},{translate:'0 0',opacity:1}],{duration:190,easing:'ease-out'});
 assetSwipe=0;
 return index===0?items:items.filter(item=>bucket(item)===categories[index]);
}
function agentPanel(panel){
 panel.classList.add('agent-settings');panel.append(el('h2','AI 生成範囲'));
 panel.append(el('p',apiScope?(apiScope.x1-apiScope.x0).toFixed(1)+' × '+(apiScope.z1-apiScope.z0).toFixed(1)+' m':
  apiCorner?'反対側の角をクリック':'道路・地形・建物を生成する範囲の対角を指定します。','info'));
 panel.append(button(apiDraft?'選択を取り消す':'範囲を指定',()=>{
  if(apiDraft)cancel();else{apiCorner=null;apiDraft=true;}
  panels();viewport.focus();
 },'cmd'));
 if(apiScope)panel.append(button('範囲を解除',()=>{apiScope=null;apiCorner=null;apiDraft=false;view.showScope(null);panels();},'cmd'));
 panel.append(button(api?'ローカル API を停止':'ローカル API を開始',()=>task(async()=>{
  if(api){await host('apiStop');api=null;apiReceipt=null;}
  else{api=await host('apiStart');notify('AI 用ローカル API を開始しました');}
  panels();
 }),'cmd'));
 if(api){
  const field=el('input');field.readOnly=true;field.value=api.Descriptor;field.onclick=()=>field.select();
  row(panel,'接続ファイル',field);
  panel.append(el('small','MCP の接続先に PID '+api.pid+' を指定できます。'));
 }
}
function scopePoint(e){return view.groundPoint(e)??view.planePoint(e,apiCorner?.[1]??workHeight);}
function scopeBounds(a,b){
 return {x0:Math.min(a[0],b[0]),x1:Math.max(a[0],b[0]),z0:Math.min(a[2],b[2]),z1:Math.max(a[2],b[2]),y:a[1]+.11};
}
function pickScope(e){
 if(!apiDraft)return;
 const p=scopePoint(e);if(!p)return;
 if(!apiCorner){apiCorner=p;panels();return;}
 const bounds=scopeBounds(apiCorner,p),dims=[bounds.x1-bounds.x0,bounds.z1-bounds.z0];
 if(Math.min(...dims)<4||Math.max(...dims)>4000){notify('生成範囲は 4〜4,000 m で選択してください');return;}
 apiScope={...bounds,id:uid(),height:apiCorner[1]};apiCorner=null;apiDraft=false;
 view.showScope(apiScope);panels();
}
function apiInside(p,margin=0){
 return apiScope&&p[0]>=apiScope.x0+margin&&p[0]<=apiScope.x1-margin&&p[2]>=apiScope.z0+margin&&p[2]<=apiScope.z1-margin;
}
function apiContext(){
 if(!apiScope||apiDraft)return null;
 const region={...apiScope};delete region.id;delete region.y;
 const roads=world.roads.filter(r=>controls(world,r).some(p=>apiInside(p))).slice(0,160)
  .map(r=>({id:r.id,type:r.type,control:controls(world,r),width:rowDimensions(r,.5).extent*2}));
 return {scope:apiScope.id,region,revision:apiRevision,name:world.name,roads,grid:world.grid,axes:'X east, Y up, Z south; metres'};
}
const goodPoint=p=>Array.isArray(p)&&p.length===3&&p.every(v=>Number.isFinite(v)&&Math.abs(v)<=100_000);
function validateApiPoint(p,margin=0){
 if(!goodPoint(p)||!apiInside(p,margin))throw Error('点または形状の外縁が生成範囲からはみ出しています');
 return p;
}
function applyRoadTerrain(request){
 const {roads=[],terrain=[]}=request;
 if(!Array.isArray(roads)||roads.length>96||!Array.isArray(terrain)||terrain.length>24||!(roads.length+terrain.length))
  throw Error('1回につき道路96区間・地形24面以内を指定してください');
 const patches=terrain.map(({boundary,faces})=>{
  if(!Array.isArray(boundary)||boundary.length<3||boundary.length>300)throw Error('地形輪郭は 3〜300 点です');
  const points=boundary.map(p=>validateApiPoint(p)),polygon=terrainPolygon(points);
  if(polygon.length!==points.length||!Array.isArray(faces)||!faces.length||faces.length>5000||
   faces.some(f=>!Array.isArray(f)||f.length!==3||!f.every(i=>Number.isInteger(i)&&i>=0&&i<polygon.length)))
   throw Error('Blender から有効な三角形が返されませんでした');
  return {id:uid(),polygon,faces,heights:points.map(p=>p[1]),height:points[0][1]};
 });
 const segments=roads.map(({type='street',control})=>{
  if(!Object.hasOwn(profiles,type)||!Array.isArray(control)||control.length!==4)
   throw Error('道路種類と Blender で生成した制御点4点を指定してください');
  const ext=rowDimensions({type,lanes:profiles[type][0],laneWidth:profiles[type][1]},.5).extent;
  const [a,c1,c2,b]=control.map(p=>validateApiPoint(p,ext));
  if(distance(a,b)<.7)throw Error('道路区間は 0.7 m 以上必要です');
  return {type,a,c1,c2,b};
 });
 const next=shot();
 const endpoint=p=>Object.keys(next.nodes).find(id=>length3(next.nodes[id],p)<.05)??node(next,p);
 const created=segments.map(({type,a,c1,c2,b})=>{
  const r=road(next,endpoint(a),endpoint(b),type,c1,c2);r.drape=false;r.manualGrade=true;return r;
 });
 connectCrossings(next,created);next.groundPatches.push(...patches);
 edit(()=>world=next);
 return {roads:created.length,terrain:patches.length};
}
async function applyBuildings(request){
 const {count=1,prompt='',image,positions,seed=request.scope+request.revision}=request;
 if(!Number.isInteger(count)||count<1||count>6||typeof prompt!=='string'||prompt.length>2000||
  positions!=null&&(!Array.isArray(positions)||positions.length!==count))throw Error('建物は 1〜6 件、プロンプトは 2,000 字以内です');
 if(typeof seed!=='string'&&typeof seed!=='number')throw Error('シードは文字列または数値を指定してください');
 const random=seededRandom(seed+':'+prompt),reference=await referenceImage(image),parts=[],reserved=[];
 if(request.scope!==apiScope?.id||request.revision!==apiRevision||!api)throw Error('生成中に範囲またはプロジェクトが変わりました');
 for(const r of world.roads)if(!view.streetGrids.has(r.id))view.streetGrids.set(r.id,streetGrid(world,r));
 const size=(value,min,max)=>{
  if(!Number.isFinite(value)||value<min||value>max)throw Error('寸法が範囲外です');
  return value;
 };
 for(let i=0;i<count;i++){
  const style=buildingStyle(prompt,random),width=size(request.width??(8+random()*11),3,120);
  const depth=size(request.depth??(7+random()*8),3,120);
  const floors=size(request.floors??(style==='industrial'?1:2+Math.floor(random()*(style==='glass'?13:5))),1,36);
  if(!Number.isInteger(floors))throw Error('階数は整数を指定してください');
  const rotation=size(request.rotation??0,-360,360)*Math.PI/180;
  const boundary=Math.max(Math.abs(Math.cos(rotation))*width+Math.abs(Math.sin(rotation))*depth,
   Math.abs(Math.sin(rotation))*width+Math.abs(Math.cos(rotation))*depth)/2+.3;
  const fits=p=>apiInside(p,boundary)&&!reserved.some(([at,margin])=>distance(at,p)<margin+boundary)&&
   !world.objects.some(o=>!o.hidden&&Math.abs(o.p[1]-p[1])<8&&distance(o.p,p)<boundary+Math.max(...(footprints[o.type]??view.custom.get(o.type)?.userData.footprint??[8]))*o.scale/2)&&
   !world.roads.some(r=>view.streetGrids.get(r.id)?.some(row=>distance(p,row.p)<row.extent+boundary&&Math.abs(p[1]-row.p[1])<4));
  let pos=null;
  if(positions){pos=validateApiPoint(positions[i],boundary);if(!fits(pos))throw Error('建物を配置する位置が他の道路・建物・配置位置と重なっています');}
  else for(let tries=0;tries<90&&!pos;tries++){
   const x=mix([apiScope.x0+boundary],[apiScope.x1-boundary],random())[0],z=mix([apiScope.z0+boundary],[apiScope.z1-boundary],random())[0];
   const p=[x,view.surfaceAt(x,z,apiScope.height)??apiScope.height,z];
   if(fits(p))pos=p;
  }
  if(!pos)throw Error('範囲内に建物の敷地を確保できませんでした');
  reserved.push([pos,boundary]);const id='generated-'+uid(),name=(prompt.trim().slice(0,38)||'自動生成建物')+' '+(i+1);
  const mesh=facadeBuilding({width,depth,floors,style,seed:seed+':'+i,image:reference});
  parts.push({id,name,mesh,p:pos,rotation,data:await view.encodeModel(mesh)});
 }
 if(request.scope!==apiScope?.id||request.revision!==apiRevision||!api)throw Error('生成中に範囲またはプロジェクトが変わりました');
 edit(()=>{
  const models={...world.models};
  for(const {id,name,mesh,p,rotation,data} of parts){
   view.registerModel(id,mesh);models[id]={name,data};place(world,id,p,rotation);
  }
  world.models=models;
 });
 return {buildings:parts.map(({id,name,p})=>({id,name,position:p}))};
}
async function pollApi(){
 if(!api||apiPolling)return;
 apiPolling=true;
 try{
  const context=apiContext(),receipt=apiReceipt,ready=Boolean(context&&!busy&&!drag&&!draft.length&&!groundPoint&&!moving);
  const next=await host('apiPoll',{context,receipt,ready});apiReceipt=null;
  if(!next)return;
  let result;
  try{
   const request=next.request;
   if(!ready||busy||drag||request.scope!==apiScope?.id||request.revision!==apiRevision)throw Error('選択範囲または編集状態が変わりました。範囲を取得し直してください');
   result={state:'applied',...(request.kind==='buildings'?await applyBuildings(request):applyRoadTerrain(request))};
   notify('AI 生成結果を配置しました　·　元に戻すで取り消せます');
  }catch(error){result={state:'rejected',error:error.message};notify('AI 生成を適用できませんでした　·　'+error.message);}
  apiReceipt={id:next.id,result};
 }catch(error){console.warn('Editor API:',error.message);}
 finally{apiPolling=false;}
}
function selectOption(parent,label,value,options,onChange){
 const input=el('select');input.setAttribute('aria-label',statusText(label));
 for(const [key,title] of options){const option=el('option',title);option.value=key;input.append(option);}
 input.value=value;input.onchange=()=>onChange(input.value);row(parent,label,input);
}
function junctionPanel(panel){
 panel.classList.add('junction-settings');panel.append(el('h2','交差分岐点の設定'));
 const joint=view.roadJoints?.find(j=>j.id===selected?.id&&j.arms.length>=3);
 if(!joint){panel.append(el('p','道路が3本以上つながる交差点をクリックしてください。','info'));return;}
 const configs=world.junctions[joint.id]??{},control=[['none','なし'],['priority','優先通行'],['stop','一時停止'],['yield','譲れ'],['signal','信号機']];
 const change=patch=>edit(()=>world.junctions[joint.id]={...configs,...patch});
 selectOption(panel,'既定の交通制御',configs.control??'none',control,v=>change({control:v}));
 toggle(panel,'横断歩道を標準表示',configs.crosswalk??false,v=>change({crosswalk:v}));
 selectOption(panel,'交差点形状',String(configs.junctionStyle??0),
  [['0','自動'],['1','街路交差点'],['2','高速道路の分岐']],v=>change({junctionStyle:Number(v)}));
 if(configs.junctionStyle===2)number(panel,'分岐の長さ m',configs.junctionLength??60,5,200,1,v=>change({junctionLength:v}));
 number(panel,'交差点の余幅 m',configs.radius??0,0,24,.5,v=>change({radius:v}));
 for(const [index,{run,end}] of joint.arms.entries()){
  const id=run.road.id,settings=configs.arms?.[id]??{},heading=el('details');heading.open=index===0;
  heading.append(el('summary','進入路 '+(index+1)+' · '+labelOf(run.road.type)));
  const set=patch=>change({arms:{...configs.arms,[id]:{...settings,...patch}}});
  selectOption(heading,'交通制御',settings.control??'inherit',[['inherit','交差点の既定'],...control],v=>set({control:v==='inherit'?null:v}));
  if(configs.junctionStyle===2)
   selectOption(heading,'分岐での役割',String(settings.branchArm??0),
    [['0','自動'],['1','流入本線'],['2','継続本線'],['3','分岐路'],['4','合流路']],v=>set({branchArm:Number(v)}));
  selectOption(heading,'横断歩道',settings.crosswalk==null?'inherit':String(settings.crosswalk),[['inherit','交差点の既定'],['true','あり'],['false','なし']],v=>set({crosswalk:v==='inherit'?null:v==='true'}));
  for(const [id,label] of [['left','左折可'],['straight','直進可'],['right','右折可'],['uturn','Uターン可']])
   toggle(heading,label,settings.turns?.[id]??id!=='uturn',v=>set({turns:{...settings.turns,[id]:v}}));
  panel.append(heading);
 }
 if(joint.arms.every(a=>a.run.road.type!=='roundway'))
  panel.append(button('環状交差点に変更',()=>{
   const next=shot();
   if(!convertJunction(next,joint.id,'roundabout')){notify('この形状は環状交差点に変更できません');return;}
   delete next.junctions[joint.id];edit(()=>{world=next;selected=null;});
  },'cmd'));
 panel.append(button('設定を初期化',()=>edit(()=>delete world.junctions[joint.id]),'cmd'));
}
function terrainDraftAt(p,addRoad){
 const points=Array.from(draft),end=points.at(-1),roadRequired=terrainMode==='road';
 const near=terrainMode!=='line'?closestRoad(world,p):null;
 const hit=near&&near.d<Math.max(3,rowDimensions(near.r,near.t).extent);
 if((roadRequired||addRoad)&&hit){
  let roadPoints=standaloneRoadRows(world,near.r).filter((_,i,rows)=>i===0||i===rows.length-1||i%4===0).map(({p:q})=>[q[0],p[1],q[2]]);
  if(end&&distance(end,roadPoints.at(-1))<distance(end,roadPoints[0]))roadPoints=roadPoints.reverse();
  if(roadRequired&&end&&distance(end,roadPoints[0])>.35)return points;
  if(end&&distance(end,roadPoints[0])<.01)roadPoints.shift();
  return points.concat(roadPoints);
 }
 if(roadRequired)return points;
 const out=hit?[near.p[0],p[1],near.p[2]]:[...p];
 return [...points,out];
}
function commitTerrain(points){
 const heights=[],polygon=terrainPolygon(points,heights),patch={id:uid(),polygon,height:heights[0]};
 if(heights.some(y=>y!==patch.height))patch.heights=heights;
 cancel();edit(()=>{world.groundPatches.push(patch);tab=null;selected={kind:'groundPatch',id:patch.id};});
}
function finishTerrain(){
 try{
  if(terrainMode==='road'){
   if(distance(draft[0],draft.at(-1))>.35)throw Error('道路だけで輪郭を閉じるか、線引き＋道路を選択してください');
   draft[draft.length-1]=draft[0];
  }
  commitTerrain(draft);
 }catch(err){notify(err.message);}
}
function carpSelected(){
 if(selected?.kind==='carpEdge'&&native?.edges[selected.id])return edgeAt(world,native,selected.id);
 if(selected?.kind==='carpDraft'){
  const r=world.carpDrafts.find(r=>r.id===selected.id);
  return r?draftEdge(world,native,r):null;
 }
 return null;
}
function changeCarp(edge,patch){
 edit(()=>{
  if(edge.kind==='carpEdge')world.carpEdits[edge.id]={...world.carpEdits[edge.id],...patch};
  else Object.assign(world.carpDrafts.find(r=>r.id===edge.id),patch);
 });
}
function carpProfile(parent,label,value,set){
 if(!native?.profiles?.length)return;
 const input=el('input');input.type='number';input.setAttribute('aria-label',statusText(label));input.min=-1;input.max=native.profiles.length-1;
 input.step=1;input.value=value;
 input.onchange=()=>{const n=Number(input.value);if(Number.isInteger(n)&&n>=-1&&n<native.profiles.length)set(n);};
 row(parent,label,input);
}
function carpInspector(panel){
 if(selected?.kind==='criterionLane'){
  const lane=native.criterionTraffic[selected.id];
  panel.append(el('h2',statusText('一般車の車線')+' #'+lane.region+'/'+lane.lane),
   el('p','一方通行（始点→終点）','info'));
  return;
 }
 if(selected?.kind==='native'){inspect(panel);return;}
 const edge=carpSelected();
 if(!edge){panel.append(el('p',carpMode==='inspect'?'経路またはノードをクリックします。':'始点と終点をクリックして経路を追加します。','info'));return;}
 const aiRoute=edge.kind==='carpEdge'&&Array.isArray(native?.criterionTraffic);
 panel.append(el('h2',edge.kind==='carpDraft'?'新規CARPリンク':
  aiRoute?statusText('レース・AI用経路')+' #'+edge.id:'純正CARPリンク '+edge.id));
 if(aiRoute)panel.append(el('small','参照元は AIDATA.BNDL'));
 if(native?.speeds.length&&edge.kind==='carpEdge'){
  panel.append(el('small','UG2 の参照元は RoutesFreeRoam.bin'));
  for(const [name,id] of [['始点',edge.a],['終点',edge.b]])panel.append(button(name+'を選択',()=>{selected={kind:'native',id};panels();highlight();},'cmd'));
  return;
 }
 function flag(label,bit,reverse=false){
  toggle(panel,label,Boolean(edge.flags&bit)!==reverse,checked=>{
   const next=checked!==reverse?edge.flags|bit:edge.flags&~bit;
   changeCarp(edge,{flags:next});
  });
 }
 if(!aiRoute){
  flag('一般車の通行を許可',CARP.noTraffic,true);
  flag('一方通行（始点→終点）',CARP.oneWay);
  flag('警察車の通行条件を反転',CARP.copsXor);
  flag('交差点内の接続リンク',CARP.decision|CARP.intersection);
  flag('交差点への入口',CARP.entrance);
  flag('始点側の車線を反転',CARP.startInverted);
  flag('終点側の車線を反転',CARP.endInverted);
 }
 flag('曲線',CARP.curved);
 if(edge.kind==='carpDraft'){
  carpProfile(panel,'使用する車線プロファイル',edge.profile??-1,v=>changeCarp(edge,{profile:v}));
  number(panel,'プレビュー速度 km/h',edge.speed??48,5,120,1,v=>changeCarp(edge,{speed:v}));
  panel.append(button('方向を反転',()=>{const maps=CARP.startInverted|CARP.endInverted,flags=(edge.flags&~maps)|
   (edge.flags&CARP.startInverted?CARP.endInverted:0)|(edge.flags&CARP.endInverted?CARP.startInverted:0);
   changeCarp(edge,{a:edge.b,b:edge.a,c1:edge.control[2],c2:edge.control[1],flags});
  },'cmd'),button('リンクを削除',removeSelected,'cmd'));
 }
 for(const [i,key] of ['a','c1','c2','b'].entries()){
  const titles=['始点','制御点 1','制御点 2','終点'];
  const b=button(titles[i],()=>{carpAnchor=key;panels();highlight();viewport.focus();},'cmd'+(carpAnchor===key?' on':''));panel.append(b);
 }
 const index=['a','c1','c2','b'].indexOf(carpAnchor),p=edge.control[index];
 for(const [i,label] of ['X','高さ','Z'].entries())number(panel,'選択点 '+label,p[i].toFixed(2),-100000,100000,.05,v=>
  setCarpPosition(edge,carpAnchor,p.map((old,k)=>i===k?v:old)));
 for(const [key,label] of [['a','始点'],['b','終点']]){
  const id=edge[key];
  if(typeof id==='number')carpProfile(panel,label+'の車線プロファイル',world.carpProfiles[id]??native?.nodeProfiles[id]??-1,
   profile=>edit(()=>{if(profile===-1)delete world.carpProfiles[id];else world.carpProfiles[id]=profile;}));
 }
}
function carpPanel(){
 const options=el('section','','panel options carp-tool'),library=titlePanel('CARP','waypoints');
 options.append(el('h2','経路ツール'));
 const controls=el('div','','segmented');
 for(const [mode,label,iconName] of [['inspect','経路・ノードを選択','mouse-pointer-2'],['straight','直線を描く','slash'],['curve','ベジェ曲線を描く','spline']]){
  const b=iconButton(iconName,label,()=>{carpMode=mode;selected=null;cancel();panels();highlight();viewport.focus();});
  b.classList.toggle('chosen',carpMode===mode);b.setAttribute('aria-pressed',String(carpMode===mode));controls.append(b);
 }
 options.append(controls);
 toggle(options,'経路にスナップ',carpSnap,v=>carpSnap=v);
 toggle(options,'レース・AI用経路',view.layerVisible('carpRace'),v=>setCarpLayer('carpRace',v));
 toggle(options,'一般車の車線',view.layerVisible('carpTraffic'),v=>setCarpLayer('carpTraffic',v));
 toggle(options,'車線と方向を表示',view.carpOverlay.lanes,v=>{
  view.carpOverlay.lanes=v;
  if(selected?.kind==='criterionLane'||native?.criterionTraffic?.length&&selected?.kind==='carpEdge'){
   selected=null;panels();highlight();
  }
  view.drawNetwork();view.invalidate();
 });
 toggle(options,'地形を透過して表示',view.carpOverlay.xray,v=>{view.carpOverlay.xray=v;view.drawNetwork();view.invalidate();});
 toggle(options,'一般車プレビュー',view.traffic.enabled,v=>{view.traffic.enabled=v;view.invalidate();});
 if(Array.isArray(native?.criterionTraffic)&&!native.criterionTraffic.length)
  options.append(el('small','一般車の車線を読み込めませんでした。TRAFFIC.BNDL を確認してください。'));
 if(carpMode!=='inspect'){
  selectOption(options,'新規配線',carpWiring,[['set','セット（レース＋一般車）'],['race','レース用のみ']],v=>{
   carpWiring=v;selected=null;cancel();panels();highlight();
  });
  toggle(options,'フリー敷設',carpFree,v=>carpFree=v);
  if(carpFree)number(options,'基準高 m',workHeight,-5000,5000,.5,v=>workHeight=v);
 }
 if(native&&!native.readOnly)options.append(button(native.speeds.length?'UG2 経路を書き出す':'CARP BUN を書き出す',exportNative,'cmd'));
 const inspect=el('div','','carp-inspect');carpInspector(inspect);
 if(native?.trafficZones?.length){
  const setup=el('details');setup.append(el('summary','一般車パターン区画'));
  setup.open=trafficZone>=0;
  const zones=native.trafficZones;
  selectOption(setup,'一般車区画',String(trafficZone),[['-1','地図上に表示しない'],
   ...zones.map((z,i)=>[String(i),'区画 '+(i+1)+' · '+z.pattern.toString(16).toUpperCase().padStart(8,'0')])],v=>{trafficZone=+v;panels();highlight();});
  if(trafficZone>=0&&zones[trafficZone]){
   const choices=[...new Set(zones.map(zone=>zone.pattern))].map(hash=>[String(hash),'#'+hash.toString(16).toUpperCase().padStart(8,'0')]);
   selectOption(setup,'交通パターン',String(world.carpTraffic[trafficZone]??zones[trafficZone].pattern),choices,v=>
    edit(()=>world.carpTraffic[trafficZone]=+v));
   setup.append(button('区画へ移動',()=>{
    const ring=zones[trafficZone].ring,a=ring.reduce((sum,p)=>sum.map((v,i)=>v+p[i]),[0,0,0]).map(v=>v/ring.length);
    const nearby=native.nodes.reduce((best,p)=>distance(a,p)<distance(a,best)?p:best,native.nodes[0]);
    view.focusRockport(a[0],a[2],Math.max(150,...ring.map(p=>distance(p,a)*2)),nearby[1]);
   },'cmd'));
  }
  inspect.append(setup);
 }
 library.append(inspect);
 drawer.append(options,library);hint();
}
function pickCarp(e,nodesOnly=false){
 if(!view.layerVisible('carp'))return null;
 const authored=view.carpOverlay.traffic&&native?.criterionTraffic?.length;
 const node=nodesOnly||(!authored&&view.carpOverlay.race)?nativePick(e):null;
 if(node||nodesOnly)return node;
 const near=view.carpPickPaths??[],v=new T.Vector3(),cursor=[e.clientX,e.clientY],radius=10;
 const rect=viewport.getBoundingClientRect(),{focus,span}=view;
 const reach=span*Math.max(2.5,rect.width/rect.height)+170;
 let hit=null,limit=radius;
 function projected(p){v.fromArray(p).project(view.camera);return [rect.left+(v.x+1)*rect.width/2,rect.top+(1-v.y)*rect.height/2,v.z];}
 for(const {edge,paths,bounds:[x0,z0,x1,z1]} of near){
  if(x0>focus.x+reach||x1<focus.x-reach||z0>focus.z+reach||z1<focus.z-reach)continue;
  for(const path of paths){
   const rows=path.map(projected);
   for(let j=1;j<rows.length;j++){
    const a=rows[j-1],b=rows[j];if(a[2]<-1||a[2]>1||b[2]<-1||b[2]>1)continue;
    const dx=b[0]-a[0],dy=b[1]-a[1],length=dx*dx+dy*dy;
    if(length<.001)continue;
    const u=T.MathUtils.clamp(((cursor[0]-a[0])*dx+(cursor[1]-a[1])*dy)/length,0,1);
    const d=Math.hypot(cursor[0]-a[0]-u*dx,cursor[1]-a[1]-u*dy);
    if(d<limit){hit={kind:edge.kind,id:edge.id};limit=d;}
   }
  }
 }
 return hit??(view.carpOverlay.race?nativePick(e):null);
}
function carpPoint(e,endpoint){
 const fallback=()=>carpFree?view.planePoint(e,workHeight):view.groundPoint(e);
 const node=endpoint&&carpSnap&&!e.altKey?pickCarp(e,true):null;
 if(node)return {p:view.nativePoint(node.id),connection:node.id};
 const p=fallback();
 if(!p)return null;
 if(endpoint&&carpSnap&&!e.altKey){
  let best=Infinity,selectedPoint=null;
  for(const r of world.carpDrafts)for(const k of ['a','b']){
   if(!Array.isArray(r[k]))continue;
   const [x,y]=view.project(r[k]),d=Math.hypot(x-e.clientX,y-e.clientY);
   if(d<best&&d<16&&Math.abs(p[1]-r[k][1])<4){best=d;selectedPoint=r[k];}
  }
  if(selectedPoint)return {p:selectedPoint,connection:selectedPoint};
 }
 return {p,connection:p};
}
function applyCarp(e){
 if(carpMode==='inspect'){
  selected=pickCarp(e);carpAnchor='a';
  const edge=carpSelected();
  if(edge){
   const available=native?.speeds.length&&edge.kind==='carpEdge'?[0,3]:[0,1,2,3];
   const rect=viewport.getBoundingClientRect(),dist=index=>{
    const [x,y]=view.project(edge.control[index]);
    return x<28||x>rect.width-28||y<100||y>rect.height-160?Infinity:Math.hypot(rect.left+x-e.clientX,rect.top+y-e.clientY);
   };
   available.sort((a,b)=>dist(a)-dist(b));
   carpAnchor=['a','c1','c2','b'][available[0]];
   if(!Number.isFinite(dist(available[0]))){
    view.focus.fromArray(cubic(edge.control,.5));view.span=Math.max(view.span,length3(edge.control[0],edge.control[3])*1.15);view.cameraUpdate();
   }
  }
  panels();highlight();return;
 }
 const curved=carpMode==='curve',last=curved?3:1;
 const point=carpPoint(e,!draft.length||draft.length===last);
 if(!point){notify('経路点の地表がありません。フリー敷設で高さを指定できます');return;}
 if(draft.length<last){draft.push(point);hint();return;}
 const a=draft[0],b=point;
 if(length3(a.p,b.p)<.4){notify('異なる位置を指定してください');return;}
 const id=uid(),c1=curved?draft[1].p:mix(a.p,b.p,1/3),c2=curved?draft[2].p:mix(a.p,b.p,2/3);
 draft=[b];edit(()=>{
  world.carpDrafts.push({id,a:a.connection,b:b.connection,c1,c2,
   flags:draftFlags(curved,carpWiring,Array.isArray(native?.criterionTraffic)),profile:-1});
  selected={kind:'carpDraft',id};carpAnchor='b';
 });
 if(!view.layerVisible('carpRace'))setCarpLayer('carpRace',true);
}
function previewCarp(e){
 if(carpMode==='inspect')return;
 const last=carpMode==='curve'?3:1,point=carpPoint(e,!draft.length||draft.length===last);
 view.overlayClear();if(!point)return;
 const p=point.p;view.ring(p,Math.max(.5,view.span*.008));
 if(!draft.length)return;
 const controls=[...draft.map(d=>d.p),p];
 const color=carpWiring==='race'?'#f1d379':'#83ddd7';
 if(controls.length===4)view.line(curvePoints({control:controls,flags:CARP.curved}),color);
 else view.line(controls,color);
}
const sameCarpNode=(a,b)=>Array.isArray(b)?Array.isArray(a)&&length3(a,b)<=.005:a===b;
function applyCarpPosition(w,edge,key,p){
 const index=['a','c1','c2','b'].indexOf(key);
 if(key==='c1'||key==='c2'){
  const patch={[key]:p,flags:edge.flags|CARP.curved};
  if(edge.kind==='carpEdge')w.carpEdits[edge.id]={...w.carpEdits[edge.id],...patch};
  else Object.assign(w.carpDrafts.find(r=>r.id===edge.id),patch);
  return;
 }
 const node=edge[key],move=edge.control[index].map((v,i)=>p[i]-v);
 if(Array.isArray(node)){
  for(const draft of w.carpDrafts)for(const [k,end] of [['c1','a'],['c2','b']]){
   if(!sameCarpNode(draft[end],node))continue;
   draft[end]=p;draft[k]=draft[k].map((v,i)=>v+move[i]);
  }
 }else if(native)applyCarpNode(w,node,p);
}
function setCarpPosition(edge,key,p){edit(()=>applyCarpPosition(world,edge,key,p));}
function applyCarpNode(w,node,p){
 const from=nodeAt(w,native,node);
 if(native.speeds.length)p=[p[0],Math.round(Math.max(-4096,Math.min(4095.875,p[1]))*8)/8,p[2]];
 const move=p.map((v,i)=>v-from[i]);
 if(native.speeds.length)w.routePositions[node]=p;else w.nativeEdits[node]=p;
 for(const [id,patch] of Object.entries(w.carpEdits))for(const [k,end] of [['c1',0],['c2',1]]){
  if(patch[k]&&native.edges[id]?.[end]===node)w.carpEdits[id]={...w.carpEdits[id],[k]:patch[k].map((v,i)=>v+move[i])};
 }
 for(const draft of w.carpDrafts)for(const [k,end] of [['c1','a'],['c2','b']])
  if(draft[end]===node)draft[k]=draft[k].map((v,i)=>v+move[i]);
}
function moveCarpNode(node,p){edit(()=>applyCarpNode(world,node,p));}
const carpDragWorld=()=>({...world,nativeEdits:{...world.nativeEdits},routePositions:{...world.routePositions},
 carpEdits:{...world.carpEdits},carpDrafts:world.carpDrafts.map(r=>({...r}))});
const carpNodeEdges=node=>edge=>[edge.a,edge.b].some(end=>sameCarpNode(end,node));
let exportTarget='mw',exportMode='package';
let physicsSource='',physicsTarget='hpr',physicsPosition=null;
function physicsTransferPanel(container){
 const base=view.rockport.session;
 const options=[];
 if(native?.edges.length&&(base?.nativeContacts||base?.w2c))
  options.push({id:'base',name:world.name,criterion:Boolean(base.hpr||base.mw2012)});
 for(const item of world.worldAssemblies){
  if(item.hidden)continue;
  const source=view.linkedSources.get(item.file);
  if(source?.routes?.edges.length&&(source.catalog.nativeContacts||source.catalog.w2c))
   options.push({id:item.id,name:item.name,criterion:Boolean(source.catalog.hpr||source.catalog.mw2012),item,source});
 }
 if(!options.length)return;
 const selected=options.find(o=>o.id===physicsSource)??options[0];
 const choice=el('details');choice.open=true;
 choice.append(el('summary','接触判定・道路ネットワークの変換'));
 if(options.length>1)selectOption(choice,'変換元',selected.id,options.map(o=>[o.id,o.name]),id=>{
  physicsSource=id;physicsPosition=null;panels();
 });
 const target=selected.criterion?'mw':physicsTarget;
 if(selected.criterion)choice.append(el('small','Most Wanted (2005) · CARP / WMC'));
 else selectOption(choice,'対象ゲーム',target,[['hpr','Hot Pursuit Remastered'],['mw2012','Most Wanted (2012)']],id=>{
  physicsTarget=id;panels();
 });
 if(!selected.item){
  if(!physicsPosition||physicsPosition.target!==target||physicsPosition.world!==world.name)
   physicsPosition={target,world:world.name,p:[selected.criterion?12000:0,0,0]};
  ['移動 X','移動 高さ','移動 Z'].forEach((label,i)=>number(choice,label,physicsPosition.p[i],-50000,50000,1,v=>{
   physicsPosition.p[i]=v;
  }));
 }
 const convert=(destination,area=null)=>task(async()=>{
  const item=selected.item;
  const placement=item?{position:item.p,pivot:item.pivot??selected.source.pivot,rotation:item.rotation,scale:item.scale}:
   {position:physicsPosition.p,pivot:[0,0,0],rotation:0,scale:1};
  const result=await host('exportWorldPhysics',{file:item?.file,target:destination,placement,area});
  if(result)notify(t('{0} を作成しました',result.name));
 });
 choice.append(button('変換 ZIP を作成…',()=>convert(target),'cmd'));
 if(selected.criterion)choice.append(button('視点周辺を W2C Addon に変換…',()=>{
  const link=selected.item?view.linkedWorlds.get(selected.item.id):null;
  const center=link?link.root.worldToLocal(view.focus.clone()):view.focus;
  const radius=T.MathUtils.clamp(view.span/(5*(link?.root.scale.x??1)),60,320);
  convert('mw-w2c',{center:center.toArray(),radius});
 },'cmd'));
 container.append(choice);
}
function gameExportPanel(){
 const page=titlePanel('ゲームに書き出し','arrow-up-right'),content=el('div','','settings');page.append(content);drawer.append(page);
 const status=el('p','要件を確認しています…');content.append(status);
 const overlay=world.worldAssemblies.filter(item=>!item.hidden),origin=overlay.length===1?view.linkedWorlds.get(overlay[0].id)?.session:view.rockport.session;
 const sourceGame=overlay.length===1&&overlay[0].game==='hpr'?'hpr':origin?.united?'world-united':origin?.world||origin?.worldPort?'world':origin?.carbon?'carbon':origin?.ug2?'ug2':origin?.w2c?'w2c':'mw';
 const omitSanJuan=Boolean(alignedUnitedReplacement(overlay)?overlay[0].omitSanJuan:origin?.united&&world.omitSanJuan);
 host('exportPlans',{sourceGame,sourceVariant:sourceGame==='world-united'?'united':sourceGame,omitSanJuan}).then(plans=>{
  if(!content.isConnected)return;content.replaceChildren();
  if(!plans.some(g=>g.id===exportTarget))exportTarget=world.projectSetup?.targetGame??'mw';
  const tiles=el('div','','game-tiles');
  for(const game of plans)tiles.append(gameTile(game,game.id===exportTarget,()=>{exportTarget=game.id;gameExportPanelRefresh();}));
  content.append(tiles);
  const target=plans.find(g=>g.id===exportTarget),card=el('div','','export-card');
  card.append(userText('strong',target.name));
  const visible=world.worldAssemblies.filter(item=>!item.hidden);
  const builtIn=target.module?.startsWith('native-export-');
  const unsupported=builtIn&&target.id==='mw'&&(visible.length>0&&(visible.length!==1||visible[0].game!=='ug2')||world.objects.some(o=>!o.hidden&&world.models[o.type]?.format==='assembly'&&!world.models[o.type].data.startsWith('ug2-')));
  const unsupportedUg2=builtIn&&target.id==='ug2'&&visible.length>0;
  const unsupportedEdits=builtIn&&world.meshPatches.some(p=>!p.key.startsWith('object:')&&!(target.id==='mw'&&visible.length===1&&visible[0].game==='ug2'&&p.key.startsWith('world:'+visible[0].id+':')));
  const worldPortEdits=target.module==='world-to-mw'&&((visible.length>0&&!alignedUnitedReplacement(visible))||world.meshPatches.length>0||Object.keys(world.nativeContacts).length>0);
  const reason=target.reason??(unsupported||unsupportedUg2?'このワールドのゲーム向け変換は未対応です。':unsupportedEdits||worldPortEdits?'この形式では既設ワールドの編集を書き出せません。プロジェクトに保存してください。':null);
  card.append(el('p',reason??(target.needsWorldReceipt?'選んだワールドに対応する変換済み世代を指定してください。':'要件を満たしています。保存先を選ぶとゲーム用 ZIP を作成します。')));
  const save=button('ゲームに書き出し',()=>{exportMode=target.mode;exportGame(target.id,target.module);},'cmd');
  save.disabled=!target.ready||Boolean(reason);card.append(save);
  if(target.id==='mw'&&builtIn&&!origin&&!visible.length&&world.carpDrafts.length){
   card.append(el('p','ナビゲーターで開始地点付近へ移動してから書き出してください。作成済みの車線の位置と進行方向を使用します。'));
   card.append(button('新規ワールドで置換…',()=>{exportMode='mw-replacement-package';exportGame('mw',target.module);},'cmd'));
  }
  if(target.id==='mw'&&sourceGame==='world-united'&&!worldPortEdits&&world.roads.some(road=>profiles[road.type]?.[3]!=='fence')){
   card.append(button('World United と作成した道路・接触・CARPを MW に書き出し…',()=>{
    exportMode='world-to-mw';exportGame('mw','frs-mw-roads');
   },'cmd'));
  }
  content.append(card);
 }).catch(error=>{status.textContent=error.message;});
 hint();
}
function gameExportPanelRefresh(){drawer.replaceChildren();gameExportPanel();}
function exportUg2World(item,pivot){return task(async()=>{
 notify('UG2 アセンブリの試験データを準備しています',15000);
 const placement={game:item.game,file:item.file,bytes:item.bytes,position:item.p,pivot,rotation:item.rotation,scale:item.scale};
 const file=await host('gameExport',{target:'ug2',input:{assemblies:[],mode:'ug2-world-preview',placedWorlds:[placement],
  ug2TestCenter:view.focus.toArray()}});
 if(file)notify(t('{0} を出力しました（{1} 区画）',file.name,file.report.pages),8500);
});}
function exportGame(target,moduleId=null){return task(async()=>{
 const visible=world.worldAssemblies.filter(item=>!item.hidden);
 const unitedReplacement=exportMode==='world-to-mw'&&alignedUnitedReplacement(visible);
 const omitSanJuan=Boolean(unitedReplacement?visible[0].omitSanJuan:view.rockport.session?.united&&world.omitSanJuan);
 const bayview=target==='mw'&&['mw-stock-package','w2c-addon'].includes(exportMode)&&visible.length===1&&visible[0].game==='ug2';
 if((!moduleId||moduleId.startsWith('native-export-'))&&visible.length&&!bayview)throw Error('W2CtoMW Addon にはベイビューを1件配置してください。');
 const placedWorlds=visible.map(item=>({id:item.id,game:item.game,file:item.file,bytes:item.bytes,position:item.p,
  pivot:item.pivot??view.linkedSources.get(item.file)?.pivot,rotation:item.rotation,scale:item.scale,
  contactEdits:Object.values(world.nativeContacts).filter(edit=>edit.placement===item.id)}));
 if(moduleId==='frs-mw-roads'){
  const {request}=frsRoadInput(world,view.structureGround());
  const scene=await meshPayload(null,'frs-mw-roads');
  if(!scene)throw Error('書き出せる道路がありません。');
  const result=await host('gameExport',{target:'mw',project:world,input:{scene,assemblies:[],mode:'world-to-mw',frsRoads:request,placedWorlds,omitSanJuan}});
  if(result)notify(result.name+' を出力しました');
  return;
 }
 if(moduleId==='nfs-hpr-to-mw'){
  const file=await host('gameExport',{target,project:world,input:{assemblies:[],mode:'hpr-w2c-addon',placedWorlds}});
  if(file)notify(t('{0} を出力しました（{1} 区画）',file.name,file.report.pages));
  return;
 }
 const assemblies=target==='mw'?world.objects.filter(o=>!o.hidden&&world.models[o.type]?.format==='assembly').map(o=>({
  id:world.models[o.type].data,position:o.p,angles:[o.pitch??0,o.rotation,o.roll??0],scale:o.scale
 })):[];
 const replacement=target==='mw'&&exportMode==='mw-replacement-package';
 const carp=replacement?{drafts:world.carpDrafts}:target==='ug2'&&view.rockport.session?.ug2?{nodes:world.nativeEdits,drafts:world.carpDrafts,
  routePermissions:world.routePermissions,routePositions:world.routePositions}:null;
 notify('ゲーム用パッケージを準備しています',15000);
 const nativeAddon=exportMode==='w2c-addon'&&!bayview;
 const contacts=nativeAddon?placedContacts(view).map(({kind,triangles,surface})=>({kind,triangles,surface})):null;
 const linkedEdits=bayview?world.meshPatches.filter(p=>p.key.startsWith('world:'+visible[0].id+':')):[];
 const replacements=linkedEdits.length?await localMeshEdits(view,host,target,placedWorlds,linkedEdits):null;
 let scene;
 try{scene=await meshPayload(null,target==='ug2'?'ug2':nativeAddon?'w2c-addon':true,replacements?.group);}
 finally{replacements?.dispose();}
 const bank=view.rockport.session?.contactBanks?.[0];
 const nativeContacts=target==='mw'&&bank?Object.values(world.nativeContacts).filter(patch=>!patch.placement&&patch.bank===bank):null;
 const project=replacement?null:(projectLayers?.document(world)??world);
 const spawnNear=replacement?[view.focus.x,view.focus.z]:null;
 const file=await host('gameExport',{target,project,input:{scene,assemblies,mode:exportMode,carp,contacts,nativeContacts,placedWorlds,spawnNear,omitSanJuan,removedWorldFaces:exportMode==='world-to-mw'?world.meshPatches:null}});
 if(file)notify(file.name+' を出力しました（'+(file.report.contactFaces!==undefined?file.report.contactFaces+' 面':file.report.pages+' 区画')+'）',8500);
});}
const contactMaterials=[['asphalt','アスファルト'],['asphalt_no_leaves','アスファルト（落ち葉なし）'],
 ['ground','コンクリート'],['concrete','コンクリート'],['metal','金属'],['grass','草地'],['dirt','土'],['gravel','砂利'],
 ['grass_shoulder','路肩の草地'],['sand','砂'],['cobble','石畳'],['stone','石'],['wood','木材'],['glass','ガラス'],
 ['railroad','線路'],['golf_green','グリーン'],['golf_rough','ラフ'],['golf_fairway','フェアウェイ'],
 ['UG2:001','アスファルト']];
const stockMaterialNames={
 '0x6CA26F9B':'concrete','0x19DB2F1E':'asphalt','0x35187254':'asphalt_no_leaves','0x772FB736':'grass',
 '0xC1C577D6':'gravel','0x52E42012':'wood','0x3830BABB':'cobble','0x02FC0FC9':'stone',
 '0x58EC09DD':'grass_shoulder','0xBA404853':'metal','0xD929E923':'dirt','0xA3840311':'golf_green',
 '0x3E25CAAB':'golf_rough','0x1A20E734':'golf_fairway','0x999ACD78':'sand','0x1D5F6D70':'glass',
 '0x121453E7':'railroad'
};
function contactMaterialOptions(values){
 const labels=new Map(contactMaterials);
 return [...new Set(values.filter(Boolean))].map(key=>[key,labels.get(stockMaterialNames[key]??key)??
  (key==='0x00000000'?'既定の材質':key)]);
}
function contactDraft(){
 return {builder:'frs',tool:contactMode,kind:contactMode==='wall'?'wall':'floor',
  points:contactPoints,height:contactHeight,twoSided:contactTwoSided,surface:contactSurface};
}
function contactsPanel(){
 const page=titlePanel('接触判定','layers'),content=el('div','','settings');
 selectOption(content,'ツール',contactMode,[['inspect','選択・編集'],['floor','床を作成'],['strip','帯状の床を作成'],['wall','壁を作成']],
  value=>{contactMode=value;contactPoints=[];contactId=null;nativeContact=null;panels();highlight();});
 selectOption(content,'表示',contactFaces,[['all','すべて'],['floor','床'],['wall','壁']],
  value=>{contactFaces=value;contactId=null;nativeContact=null;panels();highlight();});
 if(view.nativeContacts.sources().length){
  const status=el('small',view.nativeContacts.status||'周辺の接触判定を読み込み中…');
  status.id='native-contacts-status';content.append(status);
 }
 if(contactMode!=='inspect'){
  const minimum=contactMode==='wall'?2:contactMode==='strip'?4:3;
  content.append(el('small',contactMode==='strip'
   ?'左端・右端を交互にクリック（2組以上）'
   :contactMode==='wall'?'壁の下端に沿って2点以上クリック':'床の輪郭に沿って3点以上クリック'));
  toggle(content,'最初の点と同じ高さ',contactPlane,value=>contactPlane=value);
  if(contactMode==='wall'){
   number(content,'壁の高さ m',contactHeight,.25,100,.1,value=>{contactHeight=value;panels();highlight();});
   toggle(content,'両面',contactTwoSided,value=>{contactTwoSided=value;highlight();});
  }else selectOption(content,'地面材質',contactSurface,contactMaterials,value=>contactSurface=value);
  const commit=button('確定',commitContact,'cmd');
  let triangles=[];
  try{triangles=contactTriangles(contactDraft());}
  catch{content.append(el('small','FRS 接触判定エンジンを読み込めません。'));}
  commit.disabled=contactPoints.length<minimum||!triangles.length;
  content.append(el('small',t('{0} 点 / {1} 面',contactPoints.length,triangles.length/3)));
  const undo=button('最後の点を戻す',()=>{contactPoints.pop();panels();highlight();},'cmd');
  undo.disabled=!contactPoints.length;
  content.append(commit,undo,button('取り消し',()=>{contactPoints=[];panels();highlight();},'cmd'));
 }else{
  const entries=[...world.contacts,...world.contactBindings];
  if(entries.length)selectOption(content,'接触面',contactId??'',
   [['','クリックで選択'],...entries.map((entry,i)=>[entry.id,(entry.target?'メッシュ連動':entry.kind==='wall'?'壁':'床')+' '+(i+1)])],
   id=>{contactId=id||null;nativeContact=null;panels();highlight();});
  if(nativeContact){
   const picked=nativeContact,patch=world.nativeContacts[picked.id];
   const {bank,face,kind,placement}=picked,surface=patch?.surface??picked.surface;
   const points=view.nativeContacts.pointsInEditor(patch??picked);
   const changes=(next,options={})=>({bank,face,kind,placement,surface,
    points:view.nativeContacts.pointsInSource(picked,next),...options});
   content.append(el('small','既設 '+(kind==='wall'?'壁':'床')+' #'+face+(surface?' / '+surface:'')));
   if(!patch?.deleted){
    const names=view.nativeContacts.surfacesByBank.get(bank)??[];
    if(kind==='floor')selectOption(content,'地面材質',surface??'',
     contactMaterialOptions([surface,picked.surface,...names]),value=>edit(()=>{
      world.nativeContacts[picked.id]=changes(points,{surface:value});
     }));
    points.forEach((point,i)=>['X','高さ','Z'].forEach((label,axis)=>
     number(content,(i+1)+' '+label,point[axis].toFixed(3),-100000,100000,.05,value=>edit(()=>{
      const moved=points.map(p=>p.slice());moved[i][axis]=value;
      world.nativeContacts[picked.id]=changes(moved);
     }))));
    content.append(button('接触面を削除',()=>edit(()=>{
     world.nativeContacts[picked.id]=changes(points,{deleted:true});
    }),'cmd'));
   }
   if(patch)content.append(button('元の接触面に戻す',()=>edit(()=>delete world.nativeContacts[picked.id]),'cmd'));
  }
  const entry=entries.find(contact=>contact.id===contactId);
  if(entry){
   selectOption(content,'面の種類',entry.kind,[['floor','床'],['wall','壁']],kind=>edit(()=>{entry.kind=kind;entry.tool=kind;entry.height??=3;}));
   if(entry.kind==='floor')selectOption(content,'地面材質',entry.surface??'asphalt',
    contactMaterialOptions([entry.surface,'asphalt','ground']),surface=>edit(()=>entry.surface=surface));
   if(entry.points){
    entry.points.forEach((p,i)=>['X','高さ','Z'].forEach((label,axis)=>
     number(content,(i+1)+' '+label,p[axis].toFixed(2),-100000,100000,.1,value=>edit(()=>p[axis]=value))));
    if(entry.kind==='wall'){
     number(content,'高さ m',entry.height,.1,200,.1,value=>edit(()=>entry.height=value));
     toggle(content,'両面',entry.twoSided,on=>edit(()=>entry.twoSided=on));
    }
   }
   content.append(button('削除',()=>edit(()=>{
    world.contacts=world.contacts.filter(c=>c.id!==contactId);
    world.contactBindings=world.contactBindings.filter(c=>c.id!==contactId);contactId=null;
   }),'cmd'));
  }
 }
 page.append(content);drawer.append(page);
}
function commitContact(){
 const entry={id:uid(),...contactDraft()};
 try{if(!contactTriangles(entry).length)return;}
 catch{return;}
 edit(()=>{world.contacts.push(entry);contactPoints=[];contactMode='inspect';contactId=entry.id;});
}
function selectContact(e){
 if(contactMode!=='inspect'){
  const first=contactPoints[0];
  const point=first&&(contactPlane||e.altKey)?view.planePoint(e,first[1]):
   view.roadSurfacePoint(e)?.p??view.groundPoint(e)??view.planePoint(e,first?.[1]??workHeight);
  if(point&&contactPoints.length<64){contactPoints.push(point);panels();highlight();}
  return;
 }
 const ray=view.pointerRay(e),hit=view.nativeContacts.pick(view.ray);
 const [a,b,c,p]=Array.from({length:4},()=>new T.Vector3());
 let best=hit?.entry?.id??null,depth=hit?.distance??Infinity;
 nativeContact=hit&&(view.nativeContacts.faces.find(face=>face.id===hit.entry.id)??hit.entry)||null;
 for(const entry of placedContacts(view)){
  if(contactFaces!=='all'&&entry.kind!==contactFaces)continue;
  for(let i=0;i+2<entry.triangles.length;i+=3){
   if(!ray.intersectTriangle(a.fromArray(entry.triangles[i]),b.fromArray(entry.triangles[i+1]),
    c.fromArray(entry.triangles[i+2]),false,p))continue;
   const distance=ray.origin.distanceTo(p);
   if(distance<=depth){best=entry.id;depth=distance;nativeContact=null;}
  }
 }
 contactId=best;panels();highlight();
}
function panels(){
 $('#project-cm').hidden=!canProjectToCitystate(selectionItems());
 renderChangeDock();
 view.technicalTool=tab;view.applyLayers();view.invalidate();
 if(drawerExit){drawerExit.onfinish=null;drawerExit.cancel();drawerExit=null;}
 drawer.replaceChildren();$('#floating-properties').replaceChildren();
 for(const b of nav.children){b.classList.toggle('active',b.dataset.tab===tab);b.setAttribute('aria-expanded',String(b.dataset.tab===tab));}
 $('#game-export').setAttribute('aria-expanded',String(tab==='game-export'));
 $('#select').classList.toggle('active',!tab);$('#undo').disabled=!past.length;$('#redo').disabled=!future.length;
 if(!selected)refreshMaterialSelection();
 if(!tab&&!selected){const selection=el('section','','panel options');if(groupEdit)groupEditControls(selection);else selectionTools(selection);drawer.append(selection);hint();return;}
 if(groupEdit){const context=el('section','','panel options');groupEditControls(context);drawer.append(context);}
 const opts=el('section','','panel options');
 if(tab==='agent'){agentPanel(opts);drawer.append(opts);hint();return;}
 if(tab==='junctions'){junctionPanel(opts);drawer.append(opts);hint();return;}
 if(tab==='carp'){carpPanel();return;}
 if(tab==='contacts'){contactsPanel();return;}
 if(tab==='assemblies'){assemblyPanel(opts);hint();return;}
 if(tab==='game-export'){gameExportPanel();return;}
 if(tab==='map-export'){mapExportPanel();return;}
 if(['carpEdge','carpDraft','criterionLane'].includes(selected?.kind)){carpInspector(opts);$('#floating-properties').append(opts);wireInspector(opts,inspectorPivot);hint();return;}
 if(selected){inspect(opts);$('#floating-properties').append(opts);wireInspector(opts,inspectorPivot);
  refreshMaterialSelection();queueMicrotask(positionMaterialCard);hint();return;}
 if(tab==='settings'){
  const p=titlePanel('設定','settings-2');p.classList.add('settings-drawer');
  const cards=el('div','','settings-cards');p.append(cards);
  const card=title=>{const section=el('section','','settings-card'),s=el('div','','settings');section.append(el('h3',title),s);cards.append(section);return s;};
  const s=card('プロジェクト');
  selectOption(s,'言語設定',getLanguage(),languages,value=>task(()=>changeLanguage(value)));
  const nm=el('input');nm.value=world.name;nm.maxLength=120;nm.onchange=()=>{const val=nm.value.trim();if(val)edit(()=>world.name=val);};const lab=el('label','名前');lab.append(nm);s.append(lab);
  const grid=el('select');for(const x of [1,2,4,8,16]){const op=el('option',x+' m');op.value=x;op.selected=x===world.grid;grid.append(op);}grid.onchange=()=>edit(()=>world.grid=+grid.value);
  const gl=el('label','沿道グリッド間隔');gl.append(grid);s.append(gl);
  s.append(button('新規',newProject),button('開く',openProject),button('保存',()=>save(false)),button('名前を付けて保存',()=>save(true)));
  changeLayerPanel(card('変更レイヤー'));
  const display=card('3Dビュー・ナビゲーター');
  backdropSettings(display);
  number(display,'文字サイズ px',fontSize,11,22,1,setFontSize);
  number(display,'3D 表示半径 m（0＝自動）',view.rockport.range,0,12000,50,v=>streamSetting('range',v));
  number(display,'表示区画の上限',view.rockport.sectionLimit,16,256,1,v=>streamSetting('sectionLimit',Math.round(v)));
  number(display,'ゲーム表示半径 m',view.rockport.gameRange??2200,650,12000,50,v=>streamSetting('gameRange',v));
  number(display,'ナビゲーター幅 px',mapWidth,150,620,10,setMapWidth);
  display.append(el('small','WASD 移動 · Q/E 回転 · PgUp/PgDn 高さ · Shift 加速'));
  const exportCard=card('入出力・AI');
  exportCard.append(button('MapNG を取り込む…',importMapNg));
  exportCard.append(el('small','MapNG の詳細設定で GLB（実寸）を書き出します。'));
  exportCard.append(button('配置を GLB 出力',()=>exportScene()));
  if(native&&!native.readOnly)exportCard.append(button(native.speeds.length?'UG2 経路を書き出す':'CARP BUN を書き出す',exportNative));
  if(world.frsEntries)exportCard.append(el('small','FRS 原本を同梱 · '+world.frsEntries.length+' 項目 / 道路を編集用に変換'));
  const pages=world.frsEntries?.filter(n=>n.toLowerCase().endsWith('.w2p'))??[];
  if(pages.length){const select=el('select');select.ariaLabel=t('FRS 内蔵セクション');for(const n of pages){const op=userText('option',n);op.value=n;select.append(op);}
   exportCard.append(select,button('内蔵メッシュを配置',()=>task(async()=>{
    const name=select.value,data=await host('frsPage',name),id=uid(),p=await view.decodeModel(id,data,'w2p');
    edit(()=>{world.models={...world.models,[id]:{name:name.split('/').pop(),data,format:'w2p'}};place(world,id,p);});
    view.focus.fromArray(p);view.span=240;view.cameraUpdate();notify('元のワールド座標に配置しました');
   })));
  }
  if(native)exportCard.append(el('small',native.game+' · '+native.nodes.length.toLocaleString()+' ノード / '+native.edges.length.toLocaleString()+' リンク'));
  exportCard.append(button('AI 生成範囲・API',()=>setTab('agent')));
  const input=card('ゲームの読み込み');input.append(button('ゲームフォルダから開く',()=>openProject('openGameFolder')),button('純正MWを開く',()=>openProject('openMw')),button('NFS Worldを開く',()=>openProject('openWorld')),button('Carbon パルモントを開く',()=>openProject('openCarbon')));gameSettings(input);
  lightingSettings(card('SunSet・照明'));
  drawer.append(p);hint();return;
 }
 const [id,title,symbol]=tabs.find(t=>t[0]===tab);
 opts.append(el('h2',tab==='terrain'?'ブラシ設定':tab==='carp'?'経路ツール':'配置ツール'));
 if(roadBuilder()){
  const bar=el('div','','segmented road-modes');for(const [v,name,ico] of modes){const b=iconButton(ico,name,()=>{mode=v;cancel();panels();});b.setAttribute('aria-pressed',String(mode===v));if(mode===v)b.className='chosen';bar.append(b);}opts.append(bar);
  number(opts,'高度 m',elevation,-100,300,.5,v=>elevation=v);
  toggle(opts,'フリー敷設',freeRoad,v=>{freeRoad=v;cancel();panels();});
  if(freeRoad)number(opts,'基準高 m',workHeight,-5000,5000,.5,setDrawingHeight);
  if(tab==='linear'){
   toggle(opts,'道路端に接続',endSnap,v=>endSnap=v);
   toggle(opts,'沿道に固定',roadsideLock,v=>{roadsideLock=v;cancel();panels();});
   if(roadsideLock){
    number(opts,'道路端からの間隔 m',edgeOffset,0,30,.25,v=>edgeOffset=v);
    opts.append(button('沿道の左右を反転',()=>{edgeSide*=-1;if(pointerXY)preview(pointerXY);},'cmd'));
   }
   if(active()!=='footpath'){
    number(opts,'壁の高さ m',wallHeight,.4,12,.1,v=>wallHeight=v);
    if(active()!=='masonryWall'){
     const color=el('input');color.type='color';color.value=wallTint;
     color.oninput=()=>{wallTint=color.value;if(pointerXY)preview(pointerXY);};row(opts,'柵の色',color);
     opts.append(button('柵の向きを反転',()=>{wallFacing*=-1;if(pointerXY)preview(pointerXY);},'cmd'));
    }
   }
  }
  if(tab!=='linear'&&mode!=='replace'){
   toggle(opts,'道路の端点にスナップ',roadEndSnap,v=>{roadEndSnap=v;localStorage.setItem('zl-road-end-snap',v);});
   toggle(opts,'道路の中心線にスナップ',roadCenterSnap,v=>{roadCenterSnap=v;localStorage.setItem('zl-road-center-snap',v);});
   if(mode!=='grid')toggle(opts,'長さを 8 m 刻みにスナップ',lengthSnap,v=>lengthSnap=v);
  }
  if(mode==='grid')number(opts,'街区間隔 m',gridSpacing,8,160,4,v=>gridSpacing=v);
  else if(mode!=='replace')number(opts,'並行間隔 m',parallel,-160,160,1,v=>parallel=v);
  toggle(opts,'角度スナップ',angleSnap,v=>angleSnap=v);
  const upgrade=el('select');upgrade.setAttribute('aria-label',t('道路の付帯設備'));
  for(const [id,title] of finishes){const option=el('option',title);option.value=id;upgrade.append(option);}
  upgrade.value=finish;upgrade.onchange=()=>finish=upgrade.value;row(opts,'付帯設備',upgrade);
 }
 if(tab==='terrain'&&active()!=='water'){
  if(active()==='groundPatch'){
   number(opts,'新規地面の高さ m',target,-5000,5000,.5,setDrawingHeight);
   selectOption(opts,'輪郭の指定',terrainMode,[['line','線引き'],['road','道路を選択'],['hybrid','線引き＋道路'],['box','四角形']],v=>{terrainMode=v;cancel();panels();});
   if(terrainMode!=='box'){
    const finish=button('輪郭を閉じて造成',finishTerrain,'cmd');finish.disabled=draft.length<3;opts.append(finish);
   }
  }
  else{
   number(opts,'半径 m',radius,1,200,1,v=>radius=v);number(opts,'強さ %',Math.round(strength*100),1,100,1,v=>strength=v/100);
   const shape=el('select');for(const [id,name] of [['round','円形'],['soft','ソフト'],['square','四角']]){const o=el('option',name);o.value=id;shape.append(o);}
   shape.value=groundBrush;shape.onchange=()=>groundBrush=shape.value;row(opts,'ブラシ形状',shape);
  }
  if(active()==='level')number(opts,'目標の高さ m',target,-200,500,.5,v=>target=v);
 }else{
  if(tab==='buildings')toggle(opts,'建物を沿道グリッドにスナップ',buildingSnap,v=>{buildingSnap=v;localStorage.setItem('zl-building-road-grid',v);});
  if(['props','trees'].includes(tab))toggle(opts,'道路端・沿道スナップ',snap,v=>snap=v);
  if(['roads','bridges','buildings','junctions'].includes(tab))toggle(opts,'沿道グリッド',drawGrid,v=>{drawGrid=v;view.zoning(v);});
  if(['buildings','props','trees','terrain'].includes(tab)){
   toggle(opts,'道路に沿って配置',align,v=>align=v);number(opts,'回転 °',Math.round(rotation*180/Math.PI),-360,360,15,v=>rotation=v*Math.PI/180);
   number(opts,'倍率',scale,.05,50,.1,v=>scale=v);
  }
 }
 if(tab==='terrain')opts.append(button('造成面のテクスチャ…',()=>showMaterials(),'cmd'));
 if(['props','trees'].includes(tab)){
  const manner=el('select');manner.setAttribute('aria-label',t('配置方法'));
  for(const [key,label] of [['single','一点'],['line','直線配置'],['curve','曲線配置'],...(tab==='trees'?[['roadside','沿道の植生']]:[])]){
   const option=el('option',label);option.value=key;manner.append(option);
  }
  manner.value=assetPlacement==='roadside'&&tab==='props'?'single':assetPlacement;
  manner.onchange=()=>{assetPlacement=manner.value;cancel();panels();};row(opts,'配置方法',manner);
  if(manner.value!=='single')number(opts,'配置間隔 m',assetSpacing,2,75,1,v=>assetSpacing=v);
  if(manner.value==='roadside'){
   const sides=el('select');sides.setAttribute('aria-label',t('植栽する側'));
   for(const [key,label] of [['both','左右'],['left','左'],['right','右'],['median','中央']]){
    const option=el('option',label);option.value=key;sides.append(option);
   }
   sides.value=roadside;sides.onchange=()=>roadside=sides.value;row(opts,'植栽する側',sides);
  }
 }
 if(tab==='carp'&&native)opts.append(button('既存ノードを選択',()=>{
  view.setLayer('carp',true);updateLayers();tab=null;selected=null;moving={kind:'pickNative'};panels();
 },'cmd'));
 const library=titlePanel(title,symbol),list=el('div','','assets');
 wireAssetDrawer(library);
 if(gameAssetCards(library,list,tab)){library.append(list);drawer.append(opts,library);hint();return;}
 let items=[...catalog[tab]];
 for(const [id,m] of Object.entries(world.models))if((m.category??'buildings')===tab)items.push([id,m.name,m.game?'ゲームモデル':'GLB']);
 if(tab==='roads'){
  const categories=['すべて',...new Set(items.map(item=>item[3]))];
  const filters=el('div','','road-categories');
  for(const name of categories){const filter=button(name,()=>{roadCategory=name;panels();});filter.setAttribute('aria-pressed',String(roadCategory===name));filters.append(filter);}
  library.append(filters);
  if(roadCategory!=='すべて')items=items.filter(item=>item[3]===roadCategory);
 }
 items=filterAssetCards(library,list,tab,items,([id,name,sub])=>world.models[id]&&!world.models[id].game?'インポート':assetCategory(tab,id,name,sub));
 library.querySelector('small').textContent=t('{0} 種類',numberText(items.length));
 for(const [type,name,sub] of items){
  const card=button('',()=>{
   const structure=profiles[type]?.[3];
   if(tab==='bridges'&&structure!==profiles[active()]?.[3])elevation=structure==='tunnel'?-6:structure==='cut'?-2:6;
   chosen[tab]=type;cancel();panels();
  },'card'+(active()===type?' chosen':''),name);
  const img=el('img');img.alt='';img.src=thumbnail(type,view.custom.get(type));card.dataset.asset=type;
  img.loading='lazy';card.append(img,el('strong',name),el('small',sub));list.append(card);
 }
 library.append(list);
 if(tab==='buildings'){const bar=el('div','','settings');bar.append(button('＋ Blender GLB を追加',addMesh),button('MapNG を取り込む…',importMapNg));library.append(bar);}
 if(tab==='carp')library.append(el('p',native?'既存ノードは選択して編集できます。新規リンクはプロジェクトに保存します。':'地面を順にクリックして経路を作成。右クリックで終了します。','info'));
 drawer.append(opts,library);hint();
}
function hint(){
 if(materialPicking){$('#hint').textContent=t('採取する面をクリック　·　Alt＋クリックで既設面　·　Escで取消');return;}
 const roadHint=mode==='replace'?'置き換える道路をクリック':!draft.length?'始点を指定':
  mode==='continuous'?'次の接続点をクリック':
  draft.length===requiredPoints(mode)-1?(mode==='grid'?'街区の奥行きを指定':'終点を指定'):
  mode==='grid'?'街区の幅と向きを指定':'制御点を指定';
 const terrainHint=active()==='groundPatch'?(terrainMode==='box'?(groundPoint?'対角をクリックして造成':'新規地面の角を指定'):
  terrainMode==='road'?'閉じる順に道路を選択　·　Enterで造成':'輪郭をクリック　·　Shift＋クリックで道路を追加　·　Enterで造成'):active()==='slope'?(groundPoint?'勾配の終点を指定':'勾配の始点を指定'):'左ドラッグでブラシ　·　Alt+クリックで高さを採取';
 $('#hint').textContent=statusText(moving?'左クリックで対象または位置を指定　·　Esc で取消':!tab?'クリックで選択　·　Shift＋ドラッグで範囲選択　·　右ドラッグで移動':tab==='settings'?'プロジェクトと入出力':tab==='game-export'?'対象ゲームを選択':tab==='carp'?(carpMode==='inspect'?'経路またはノードを選択':carpMode==='straight'?(draft.length?'終点を指定':'始点を指定'):['始点を指定','始点側の制御点を指定','終点側の制御点を指定','終点を指定'][draft.length])+'　·　右クリックで終了':tab==='agent'?'生成するエリアの対角をクリック':tab==='junctions'?'交差点をクリックして設定':tab==='terrain'&&active()!=='water'?terrainHint:roadBuilder()?roadHint+'　·　右クリックで終了':'クリックで配置　·　右ドラッグで移動');
}
function updateStats(){
 $('#stats').textContent=t('道路 {0}　配置物 {1}',numberText(world.roads.length),numberText(world.objects.length));
}
function refreshRoadPaint(){
 const project=world;
 loadRoadPaintCompanions(project,view.rockport,()=>{if(world===project)sync();});
}
function sync(){world.modelClassifications??=structuredClone(baseClassificationRules);view.sync(world,native);refreshRoadPaint();$('#project-name').textContent=world.name;updateStats();updateLayers();panels();updateMap(true);highlight();updateLayerHighlight();}
let mapBounds,navigatorBounds;
const mapBase=el('canvas');
const mapStyles={
 navigator:{dark:'#394b41',water:'#426b6a',road:'#ced9bf',outline:null},
 mw:{dark:'#24251e',water:'#272d29',road:'#ecd8a9',outline:'#685a3c'},
 ug2:{dark:'#172216',water:'#12232a',road:'#b8f584',outline:'#406a35'},
 carbon:{dark:'#161b2a',water:'#202849',road:'#c8dcf5',outline:'#576c99'},
 undercover:{dark:'#293023',water:'#273b3a',road:'#f7d48d',outline:'#8b6741'},
 world:{dark:'#1d2933',water:'#253d4b',road:'#a8e9e7',outline:'#3c767d'}
};
function renderMap(cv,template,{radar=false}={}){
 const ctx=cv.getContext('2d'),style=mapStyles[template];
 const session=view.rockport.session,replaceBase=world.projectSetup?.replaceBaseVisual;
 const omitBase=Boolean(session?.united&&world.omitSanJuan);
 const mapLines=replaceBase?[]:(session?.mapLines??[]).filter(ring=>!omitBase||!ring.every(sanJuanRoad));
 const sections=replaceBase?[]:(session?.sections??[]).filter(s=>s.id>=0&&!s.backdrop&&
  (!omitBase||!sanJuanSection(s.id))&&(!s.libraryOnly||view.layerVisible('assetLibrary')));
 const baseRoads=replaceBase?null:native,island=omitBase?sanJuanNodeIds(baseRoads):null;
 const drafts=world.carpDrafts.map(r=>draftEdge(world,native,r)).filter(Boolean);
 const linked=world.worldAssemblies.filter(item=>!item.hidden).flatMap(item=>{
  const source=view.linkedSources.get(item.file);
  if(!source)return [];
  const [px,py,pz]=item.pivot??source.pivot,c=Math.cos(item.rotation)*item.scale,s=Math.sin(item.rotation)*item.scale;
  const transform=([x,y,z])=>[item.p[0]+(x-px)*c+(z-pz)*s,item.p[1]+(y-py)*item.scale,item.p[2]-(x-px)*s+(z-pz)*c];
  const omit=item.game==='world-united'&&item.omitSanJuan;
  const excluded=omit?sanJuanNodeIds(source.routes):null;
  return [{source,transform,omit,extent:omit?[]:source.outline.map(transform),
   nodes:source.routes?.nodes?.map((point,i)=>excluded?.has(i)?null:transform(point))??
   source.catalog.sections.filter(s=>s.id>=0&&!s.libraryOnly&&!s.backdrop&&(!omit||!sanJuanSection(s.id)))
    .map(s=>transform([s.x,s.y,s.z]))}];
 });
 const coastMap=world.landscape==='coast';let pts=[...Object.values(world.nodes),...(baseRoads?.nodes??[]).filter((_,i)=>!island?.has(i)),...world.paths.flat(),
  ...drafts.flatMap(edge=>edge.control),
  ...linked.flatMap(item=>[...item.nodes.filter(Boolean),...item.extent]),
  ...mapLines.flat(),...sections.map(s=>[s.x,s.y,s.z])];
 if(!pts.length)pts=world.objects.map(o=>o.p);
 let x0=-240,x1=240,z0=-120,z1=120;
 if((!coastMap||linked.length||drafts.length)&&pts.length){const box=new T.Box3();for(const p of pts)box.expandByPoint(new T.Vector3(...p));x0=box.min.x-30;x1=box.max.x+30;z0=box.min.z-30;z1=box.max.z+30;}
 const k=Math.min(cv.width/(x1-x0),cv.height/(z1-z0));const cx=(x0+x1)/2,cz=(z0+z1)/2;
 const xy=p=>[(p[0]-cx)*k+cv.width/2,(p[2]-cz)*k+cv.height/2];
 if(!radar){
  ctx.fillStyle=style.dark;ctx.fillRect(0,0,cv.width,cv.height);
  if(coastMap){
   ctx.beginPath();ctx.moveTo(0,cv.height);for(let x=-300;x<301;x+=3){const z=69+15*Math.sin(x/64)+7*Math.sin(x/27);ctx.lineTo(...xy([x,0,z]));}ctx.lineTo(cv.width,cv.height);ctx.fillStyle=style.water;ctx.fill();
  }
 }
 if(!radar&&view.rockport.session?.w2c){
  ctx.beginPath();
  for(const s of sections){
   const [x,y]=xy([s.x,0,s.z]);ctx.rect(x,y,1.25,1.25);
  }
  ctx.fillStyle=template==='navigator'?'#94bb9b78':style.outline;ctx.fill();
 }
 const line=c=>{ctx.moveTo(...xy(c[0]));ctx.bezierCurveTo(...xy(c[1]),...xy(c[2]),...xy(c[3]));};
 const polyline=p=>{if(p.length<2)return;ctx.moveTo(...xy(p[0]));for(const point of p.slice(1))ctx.lineTo(...xy(point));};
 ctx.beginPath();
 for(const r of world.roads)line(controls(world,r));
 for(const edge of drafts)line(edge.control);
 for(const {source,transform,nodes,omit} of linked){
  if(source.routes)for(const [i,[a,b]] of source.routes.edges.entries()){
   if(!nodes[a]||!nodes[b])continue;
   const link=source.routes.links?.[i];
   if(link?.c1&&link?.c2)line([nodes[a],transform(link.c1),transform(link.c2),nodes[b]]);
   else{ctx.moveTo(...xy(nodes[a]));ctx.lineTo(...xy(nodes[b]));}
  }else if(source.catalog.mapLines?.length)for(const ring of source.catalog.mapLines){if(!omit||!ring.every(sanJuanRoad))polyline(ring.map(transform));}
  else for(const point of nodes)ctx.rect(...xy(point),1.4,1.4);
 }
 if(baseRoads&&!(session?.hpr&&mapLines.length))for(const [i,[a,b]] of baseRoads.edges.entries()){
  if(island?.has(a)||island?.has(b))continue;
  const start=view.nativePoint(a),end=view.nativePoint(b),patch=world.carpEdits[i],link=native.links?.[i];
  const c1=patch?.c1??link?.c1,c2=patch?.c2??link?.c2;
  if(c1&&c2)line([start,c1,c2,end]);else{ctx.moveTo(...xy(start));ctx.lineTo(...xy(end));}
 }
 else if(mapLines.length)for(const ring of mapLines)polyline(ring);
 else for(const section of sections){
  const [x,y]=xy([section.x,0,section.z]);ctx.rect(x,y,1.4,1.4);
 }
 const width=template==='navigator'?(native||drafts.length>100 ? .8 : 2):Math.max(1,cv.width/1024);
 ctx.lineCap='round';ctx.lineJoin='round';
 if(style.outline){ctx.strokeStyle=style.outline;ctx.lineWidth=width*2.4;ctx.stroke();}
 ctx.strokeStyle=style.road;ctx.lineWidth=width;ctx.stroke();
 return {k,cx,cz,xMin:cx-cv.width/(2*k),xMax:cx+cv.width/(2*k),zMin:cz-cv.height/(2*k),zMax:cz+cv.height/(2*k)};
}
function renderMapBase(cv){
 mapBase.width=cv.width;mapBase.height=cv.height;
 mapBounds=renderMap(mapBase,'navigator');
}
let mapTemplate='mw',mapResolution=2048,mapExportType='both';
function mapExportPanel(){
 const page=titlePanel('マップの書き出し','map-pin'),content=el('div','','settings');
 selectOption(content,'テンプレート',mapTemplate,[['mw','Most Wanted'],['ug2','Underground 2'],['carbon','Carbon'],
  ['undercover','Undercover'],['world','NFS World']],value=>mapTemplate=value);
 selectOption(content,'種類',mapExportType,[['both','ワールドマップとレーダー'],['world','ワールドマップ'],['radar','レーダー']],value=>mapExportType=value);
 selectOption(content,'解像度',[512,1024,2048,4096].includes(mapResolution)?String(mapResolution):'2048',
  [512,1024,2048,4096].map(size=>[String(size),size+' × '+size]),value=>mapResolution=Number(value));
 content.append(button('PNG と座標情報を出力…',()=>task(async()=>{
  const output=el('canvas');output.width=output.height=mapResolution;
  const images={};let bounds;
  for(const kind of mapExportType==='both'?['world','radar']:[mapExportType]){
   bounds=renderMap(output,mapTemplate,{radar:kind==='radar'});
   images[kind]=output.toDataURL('image/png').split(',')[1];
   output.getContext('2d').clearRect(0,0,output.width,output.height);
  }
  const file=await host('exportMap',{template:mapTemplate,size:mapResolution,images,bounds});
  if(file)notify(file+' を出力しました');
 }),'cmd'));
 page.append(content);drawer.append(page);
}
function updateMap(rebuild=false){
 const cv=$('#minimap'),ctx=cv.getContext('2d');if(!ctx)return;
 if(rebuild||!mapBounds||mapBase.width!==cv.width||mapBase.height!==cv.height)renderMapBase(cv);
 const outline=view.worldPreviewOutline();
 let {k,cx,cz}=mapBounds;
 if(outline){
  const {xMin,xMax,zMin,zMax}=mapBounds,margin=8/k;
  const x0=Math.min(xMin,...outline.map(p=>p[0]-margin)),x1=Math.max(xMax,...outline.map(p=>p[0]+margin));
  const z0=Math.min(zMin,...outline.map(p=>p[2]-margin)),z1=Math.max(zMax,...outline.map(p=>p[2]+margin));
  k=Math.min(cv.width/(x1-x0),cv.height/(z1-z0));cx=(x0+x1)/2;cz=(z0+z1)/2;
 }
 const project=(px,pz)=>[(px-cx)*k+cv.width/2,(pz-cz)*k+cv.height/2];
 navigatorBounds={k,cx,cz};
 if(outline){
  ctx.fillStyle=mapStyles.navigator.dark;ctx.fillRect(0,0,cv.width,cv.height);
  ctx.drawImage(mapBase,...project(mapBounds.xMin,mapBounds.zMin),cv.width*k/mapBounds.k,cv.height*k/mapBounds.k);
 }else ctx.drawImage(mapBase,0,0);
 const [x,z]=project(view.focus.x,view.focus.z);
 if(outline){
  ctx.save();ctx.beginPath();
  for(const [i,[px,,pz]] of outline.entries())
   ctx[i?'lineTo':'moveTo'](...project(px,pz));
  ctx.closePath();ctx.fillStyle='#8effe033';ctx.fill();ctx.strokeStyle='#8effe0';ctx.setLineDash([5,3]);ctx.lineWidth=1.7;ctx.stroke();ctx.restore();
 }
 ctx.strokeStyle='#a4ebdb';ctx.lineWidth=1.7;ctx.save();ctx.translate(x,z);ctx.rotate(-view.yaw);
 const wid=view.span*k*.75,hei=view.span*k*.48;ctx.strokeRect(-wid/2,-hei/2,wid,hei);ctx.restore();ctx.fillStyle='#bcf8e0';ctx.beginPath();ctx.arc(x,z,3,0,Math.PI*2);ctx.fill();
 $('#scale').textContent=Math.round(view.span/5)+' m';$('#needle').style.transform='rotate('+(-view.yaw)+'rad)';
 if(view.rockport.gamePreview){
  const {x,y,z}=view.camera.position;
  $('#coord').textContent=t('視点 X {0}　Y {1}　Z {2}',x.toFixed(1),y.toFixed(1),z.toFixed(1));
 }
}
$('#minimap').onclick=e=>{
 const cv=e.target,b=cv.getBoundingClientRect(),p=navigatorBounds;
 const x=((e.clientX-b.left)/b.width-.5)*cv.width/p.k+p.cx,z=((e.clientY-b.top)/b.height-.5)*cv.height/p.k+p.cz;
 if(view.rockport.session||view.linkedWorlds.size)view.focusRockport(x,z,Math.min(view.span,700));
 else{view.focus.x=x;view.focus.z=z;view.cameraUpdate();}
};
let mapWidth=Math.min(620,Math.max(150,Number(localStorage.getItem('zl-map-width'))||158));
function setMapWidth(value){
 mapWidth=Math.round(Math.min(620,Math.max(150,value)));localStorage.setItem('zl-map-width',String(mapWidth));
 $('.navigator').style.setProperty('--map-width',mapWidth+'px');
 const canvas=$('#minimap'),pixelRatio=Math.min(2,devicePixelRatio);
 canvas.width=Math.floor(mapWidth*pixelRatio);canvas.height=Math.round(canvas.width*.514);
 updateMap();
}
const mapSize=$('#map-size');
let mapDrag=null;
mapSize.onpointerdown=e=>{mapDrag={x:e.clientX,width:mapWidth};mapSize.setPointerCapture(e.pointerId);};
mapSize.onpointermove=e=>{if(mapDrag)setMapWidth(mapDrag.width+mapDrag.x-e.clientX);};
mapSize.onlostpointercapture=()=>{mapDrag=null;if(tab==='settings')panels();};
mapSize.onkeydown=e=>{if(!['ArrowLeft','ArrowRight'].includes(e.key))return;e.preventDefault();e.stopPropagation();setMapWidth(mapWidth+(e.key==='ArrowLeft'?10:-10));};
const mapExport=iconButton('arrow-up-right','ワールドマップ・レーダーマップを書き出す',()=>setTab('map-export'));
mapExport.id='map-export';$('.navigator').append(mapExport);
$('#map-toggle').onclick=()=>{const map=$('#minimap');map.hidden=!map.hidden;mapSize.hidden=mapExport.hidden=map.hidden;$('#map-toggle').setAttribute('aria-expanded',String(!map.hidden));};
setMapWidth(mapWidth);
function streamSetting(key,value){
 view.rockport[key]=value;localStorage.setItem('zl-view-'+key,String(value));view.rockport.schedule();
}
function placedHeight(p,reference){
 if(p[0]===reference[0]&&p[2]===reference[2])return reference[1];
 return view.surfaceAt(p[0],p[2],reference[1]);
}
function editorPoint(e){
 if(drawingPlaneTool()){
  if(placementHeight!==null)return view.planePoint(e,placementHeight);
  return view.placementSurface(e)??view.planePoint(e,tab==='terrain'?target:workHeight);
 }
 if(tab==='assemblies')return view.planePoint(e,wholeWorldChoice?wholeWorldHeight:workHeight);
 if(tab==='buildings'&&buildingSnap&&!e.altKey){
  const ground=view.groundPoint(e);
  if(ground)return ground;
  const hit=view.roadSurfacePoint(e)?.p;
  if(hit)return hit;
  const plane=view.planePoint(e,workHeight);
  if(plane&&buildingPose(plane,active(),true))return plane;
  return null;
 }
 if(tab==='bridges'&&(roadEndSnap||roadCenterSnap)&&!e.altKey){const hit=view.roadSurfacePoint(e);if(hit)return hit.p;}
 return view.groundPoint(e);
}
function inspectorPivot(){
 const r=gizmoRoad(),pivot=r?roadPosition(world,r,.5):selectionCenter();
 if(pivot)return view.project(pivot);
 if(selected?.kind==='native')return view.project(view.nativePoint(selected.id));
 if(selected?.kind==='path')return view.project(world.paths[selected.id]?.[0]??[0,0,0]);
 return null;
}
function edgePoint(raw){
 const roads=world.roads.filter(r=>profiles[r.type][3]!=='fence');
 const first=draft[0]?.edge;
 const hit=closestRoad({...world,roads:first?roads.filter(r=>r.id===first):roads},raw);
 if(!hit||hit.d>Math.max(15,view.span*.13))return null;
 return {edge:hit.r.id,t:hit.t,p:edgeSample(hit.r,hit.t)};
}
function edgeSample(r,t){
 const c=controls(world,r),p=roadPosition(world,r,t,c),a=cubic(c,Math.max(0,t-.002)),b=cubic(c,Math.min(1,t+.002));
 const dx=b[0]-a[0],dz=b[2]-a[2],scale=edgeSide*(roadExtentAt(rowDimensions(r,t),edgeSide)+edgeOffset)/Math.max(.001,Math.hypot(dx,dz));
 return [p[0]-dz*scale,p[1]+elevation,p[2]+dx*scale];
}
function roadSegments(points){
 if(tab!=='linear'||!roadsideLock){
  const segments=laidSegments(points,mode,gridSpacing,parallel);
  if(tab!=='bridges'||profiles[active()]?.[3]!=='tunnel'||elevation>=0)return segments;
  return segments.map(s=>{
   if(!(s.a.id||s.a.road)||!(s.b.id||s.b.road))return s;
   const depth=Math.min(-elevation/.75,distance(s.a.p,s.b.p)*.075);
   const c1=[...(s.c1??mix(s.a.p,s.b.p,1/3))],c2=[...(s.c2??mix(s.a.p,s.b.p,2/3))];
   c1[1]-=depth;c2[1]-=depth;
   return {...s,c1,c2,manualGrade:true};
  });
 }
 const [start,end]=[points[0],points.at(-1)],r=world.roads.find(r=>r.id===start.edge);
 if(!r||end.edge!==r.id||distance(start.p,end.p)<.7)return [];
 const n=Math.min(160,Math.max(1,Math.ceil(distance(start.p,end.p)/3)));
 const path=Array.from({length:n+1},(_,i)=>i===0?start:i===n?end:{p:edgeSample(r,start.t+(end.t-start.t)*i/n)});
 return path.slice(1).map((b,i)=>({a:path[i],b,manualGrade:true}));
}
function roadPoint(raw,endpoint=true,height=elevation,e=null){
 if(tab==='linear'&&roadsideLock)return edgePoint(raw);
 const target=[raw[0],raw[1]+height,raw[2]],gap=Math.max(.65,Math.min(12,view.span*.021));
 if(endpoint&&!e?.altKey){
  const useEnds=tab==='linear'?endSnap:roadEndSnap,useCenter=tab==='linear'?false:roadCenterSnap;
  const structure=tab==='bridges';
  const direct=e&&(structure||height===0)&&(useEnds||useCenter)?view.roadSurfacePoint(e):null;
  const start=draft[0]?.p;
  const locked=drawingPlaneTool()&&placementHeight!==null;
  const clicked=direct&&(!locked||Math.abs(direct.p[1]-target[1])<.01)&&(structure||!start||Math.abs(start[1]-direct.p[1])<=Math.max(.95,distance(start,direct.p)*.15))?direct:null;
  const aim=clicked?.p??target,roads=world.roads.filter(r=>profiles[r.type]?.[3]!=='fence');
  if(useEnds){
   let best=null;
   for(const id of new Set(roads.flatMap(r=>[r.a,r.b]))){
    const p=world.nodes[id],d=distance(p,aim);
    if(d<=gap&&Math.abs(p[1]-aim[1])<(locked ? .01 : .9)&&(!best||d<best.d))best={p:[...p],id,d,snapped:'端点'};
   }
   if(!best&&structure&&e&&!clicked&&!locked){
    for(const id of new Set(roads.flatMap(r=>[r.a,r.b]))){
     const p=world.nodes[id];if(distance(p,raw)>gap*2)continue;
     const q=view.project(p),d=Math.hypot(q[0]-e.clientX,q[1]-e.clientY);
     if(d<=14&&(!best||d<best.d))best={p:[...p],id,d,snapped:'端点'};
    }
   }
   if(best)return best;
  }
  if(useCenter){
   const h=closestRoad({...world,roads},aim,{height:locked ? .01 : clicked ? 2 : .9,filter:r=>!clicked||r.id===clicked.id});
   if(h&&h.d<=Math.max(gap,clicked?rowDimensions(h.r,h.t).extent+.25:gap)&&h.t>.0001&&h.t<.9999)
    return {p:h.p,road:h.r.id,t:h.t,snapped:'中心線'};
  }
 }
 return {p:target};
}
function aimedRoadPoint(raw,e){
 if(tab==='linear'&&roadsideLock)return edgePoint(raw);
 const endpoint=!draft.length||draft.length>=requiredPoints(mode)-1;
 const direct=roadPoint(raw,endpoint,elevation,e);
 if(direct.snapped||(!angleSnap&&!lengthSnap)||!draft.length||mode==='replace'||e.altKey)return direct;
 const anchor=draft.at(-1).p,dx=raw[0]-anchor[0],dz=raw[2]-anchor[2],len=Math.hypot(dx,dz);
 const heading=Math.atan2(dz,dx),angle=angleSnap?Math.round(heading/(Math.PI/12))*Math.PI/12:heading;
 const length=lengthSnap&&len>=4?Math.round(len/8)*8:len;
 const p=[anchor[0]+length*Math.cos(angle),raw[1],anchor[2]+length*Math.sin(angle)];
 const y=freeRoad?p[1]:placedHeight(p,raw);return y===null?(endpoint?null:roadPoint(p,false)):roadPoint([p[0],y,p[2]],endpoint,elevation,e);
}
function resolvePoint(point){
 if(point.id&&world.nodes[point.id])return point.id;
 if(point.road){
  const intended=closestRoad(world,point.p,{height:.75,filter:r=>r.id===point.road});
  const h=intended?.d<.12?intended:closestRoad(world,point.p,{height:.75,filter:r=>profiles[r.type]?.[3]!=='fence'});
  if(h&&h.d<.12){if(h.t<.0001)return h.r.a;if(h.t>.9999)return h.r.b;return split(world,h.r,h.t);}
 }
 return node(world,[...point.p]);
}
function createRoads(segments,defaultType,height=elevation){
 const resolved=new Map();
 const resolve=p=>{
  if(p.id)return p.id;
  const key=p.p.map(value=>Math.round(value*100)).join(',');
  if(resolved.has(key))return resolved.get(key);
  const match=Object.entries(world.nodes).find(([,q])=>length3(q,p.p)<.08);
  const id=match?.[0]??resolvePoint(p);resolved.set(key,id);return id;
 };
 return segments.map(({a,b,c1,c2,type,groundProfile,manualGrade,smoothJoin})=>{
  const from=resolve(a),to=resolve(b);if(from===to)return null;
  const segment=road(world,from,to,type??defaultType,c1,c2);segment.finish=finish;
  if(smoothJoin)segment.smoothJoin=true;
  if(groundProfile){segment.groundProfile=groundProfile;segment.drape=false;}
  else if(height!==0||manualGrade||freeRoad&&roadBuilder()){segment.drape=false;segment.manualGrade=true;}
  if(profiles[segment.type][3]==='fence'){
   Object.assign(segment,{wallHeight,tint:wallTint,facing:wallFacing,markings:false});
  }
  return segment;
 }).filter(Boolean);
}
function buildingPose(raw,type,loose=false){
 const size=footprints[type]??view.custom.get(type)?.userData.footprint??[8,8];
 return streetBuildingPose(world,raw,size[1]*scale,true,loose,view.streetGrids);
}
function objPose(raw,type,free=false){
 if(tab==='buildings'&&buildingSnap&&!free){
  const ground=view.surfaceAt(raw[0],raw[2],raw[1]);
  const near=buildingPose(raw,type,ground===null);
  if(near){
   const y=placedHeight(near.p,raw);
   if(y!==null||!profiles[near.road.type]?.[3])return {p:[near.p[0],y??near.p[1],near.p[2]],rot:near.rot+rotation};
  }
  if(ground===null)return null;
 }
 const p=[...raw];let rot=rotation;const size=footprints[type]??view.custom.get(type)?.userData.footprint??[8,8];
 if(align&&tab!=='terrain'){
  const near=closestRoad(world,raw);
  if(near&&Math.abs(near.p[1]-raw[1])<1.5&&near.d<near.r.laneWidth*near.r.lanes/2+size[1]*scale/2+8){
   if(snap){
    const c=controls(world,near.r),len=Math.max(1,distance(c[0],c[1])+distance(c[1],c[2])+distance(c[2],c[3]));
    const t=Math.min(1,Math.round(near.t*len/world.grid)*world.grid/len);
    near.p=roadPosition(world,near.r,t,c);const a=cubic(c,Math.max(0,t-.001)),b=cubic(c,Math.min(1,t+.001));near.yaw=Math.atan2(a[2]-b[2],b[0]-a[0]);
   }
   const nx=Math.sin(near.yaw),nz=Math.cos(near.yaw),side=(raw[0]-near.p[0])*nx+(raw[2]-near.p[2])*nz>=0?1:-1;
   const off=near.r.lanes*near.r.laneWidth/2+1.5+size[1]*scale/2;
   p[0]=near.p[0]+side*nx*off;p[2]=near.p[2]+side*nz*off;rot=near.yaw+(side===1?Math.PI:0)+rotation;
  }
 }
 p[1]=placedHeight(p,raw);return p[1]===null?null:{p,rot};
}
function footprint(type,p,angle,s){
 const size=footprints[type]??view.custom.get(type)?.userData.footprint??[8,8],x=Math.cos(angle),z=-Math.sin(angle);
 return [[-1,-1],[1,-1],[1,1],[-1,1]].map(([i,j])=>[p[0]+(i*size[0]*x-j*size[1]*z)*s/2,p[1]+.2,p[2]+(i*size[0]*z+j*size[1]*x)*s/2]);
}
function overlaps(a,b){for(const box of [a,b])for(let i=0;i<2;i++){
 const x=box[i+1][2]-box[i][2],z=box[i][0]-box[i+1][0],proj=p=>x*p[0]+z*p[2];
 const aa=a.map(proj),bb=b.map(proj);
 if(Math.max(...aa)<=Math.min(...bb)+.01||Math.max(...bb)<=Math.min(...aa)+.01)return false;
}return true;}
function occupied(type,p,rot){if(tab!=='buildings')return false;
 const shape=footprint(type,p,rot,scale);
 return world.objects.some(o=>(world.models[o.type]||catalog.buildings.some(([id])=>id===o.type))&&Math.abs(o.p[1]-p[1])<2&&overlaps(shape,footprint(o.type,o.p,o.rotation,o.scale)));
}
function nativePick(e){
 if(!native||!view.layerVisible('carp'))return null;const rect=viewport.getBoundingClientRect();let best=null,d=16;
 const v=new T.Vector3();for(let i=0;i<native.nodes.length;i++){
  v.fromArray(view.nativePoint(i)).project(view.camera);if(v.z<-1||v.z>1)continue;
  const sep=Math.hypot(rect.left+(v.x+1)*rect.width/2-e.clientX,rect.top+(1-v.y)*rect.height/2-e.clientY);
  if(sep<d){d=sep;best={kind:'native',id:i};}
 }return best;
}
function gizmoButtons(panel,allowRotate=true){
 const activeMode=allowRotate?gizmoMode:'move';
 for(const [mode,label,key] of [['move','移動ギズモ','G'],['rotate','回転ギズモ','R']]){
  const b=button(label,()=>setGizmoMode(mode),'cmd'+(activeMode===mode?' on':''),label+' ('+key+')');
  b.dataset.gizmoMode=mode;b.disabled=mode==='rotate'&&!allowRotate;
  b.onpointerdown=e=>{if(e.button===0)e.preventDefault();};
  b.setAttribute('aria-pressed',String(activeMode===mode));panel.append(b);
 }
}
function setGizmoMode(mode){
 const road=gizmoRoad();
 if(mode==='rotate'&&road&&(!isEndpoint(roadAnchor)||profiles[road.type][3]==='fence'))return;
 gizmoMode=mode;moving=null;viewport.focus();
 for(const command of document.querySelectorAll('[data-gizmo-mode]')){
  const active=command.dataset.gizmoMode===mode&&!command.disabled;
  command.classList.toggle('on',active);command.setAttribute('aria-pressed',String(active));
 }
 highlight();
}
const isEndpoint=key=>key==='a'||key==='b';
function chooseRoadAnchor(key){
 roadAnchor=key;
}
function gizmoRoad(){
 return selected?.kind==='road'?world.roads.find(r=>r.id===selected.id):null;
}
function extendSelectedRoad(){
 const source=gizmoRoad();if(!source||!isEndpoint(roadAnchor)||profiles[source.type][3]==='fence')return;
 const targets=view.groundTargets();
 edit(()=>{
  const continuation=extendRoad(world,source,roadAnchor,(x,y,z)=>view.surfaceAt(x,z,y,targets));
  connectCrossings(world,[continuation]);
  selected={kind:'road',id:continuation.id};roadAnchor='b';gizmoMode='move';
 });
 viewport.focus();
}
function drawGizmo(pivot=null,anchors=null){
 if(!gizmo)return;
 if(view.rockport.gamePreview){gizmo.draw(null,'move');return;}
 if(selected?.kind==='native'){gizmo.draw(pivot??view.nativePoint(selected.id),'move');return;}
 const edge=carpSelected();
 if(edge){
  if(native?.speeds.length&&edge.kind==='carpEdge'){
   if(carpAnchor!=='a'&&carpAnchor!=='b')carpAnchor='a';
   anchors??=[{p:edge.control[0],key:'a',label:'始'},{p:edge.control[3],key:'b',label:'終'}];
  }
  anchors??=edge.control.map((p,i)=>({p,key:['a','c1','c2','b'][i],label:['始','1','2','終'][i]}));
  gizmo.draw(pivot??anchors.find(item=>item.key===carpAnchor).p,'move',anchors,carpAnchor);return;
 }
 const road=gizmoRoad();
 if(road&&!moving&&!materialPicking){
  anchors??=controls(world,road).map((p,i)=>({p,key:['a','c1','c2','b'][i],label:['始','1','2','終'][i]}));
  const rotate=isEndpoint(roadAnchor)&&profiles[road.type][3]!=='fence'&&gizmoMode==='rotate';
  const heading=roadHeading(world,road,roadAnchor);
  gizmo.draw(pivot??anchors.find(item=>item.key===roadAnchor).p,rotate?'rotate':'move',anchors,roadAnchor,
   rotate?[Math.cos(heading),0,-Math.sin(heading)]:null);
 }else gizmo.draw(moving||materialPicking?null:pivot??selectionCenter(),gizmoMode);
}
function movedRoadState(road,key,point){
 const next={...world,nodes:{...world.nodes},roads:world.roads.map(r=>({...r}))},r=next.roads.find(r=>r.id===road.id);
 const endpoint=key==='a'||key==='b';
 if(endpoint)moveNode(next,r[key],point);else r[key]=point;
 const affected=endpoint?next.roads.filter(item=>item.a===r[key]||item.b===r[key]):[r];
 return {next,r,affected};
}
function rotatedRoadState(road,key,angle,bank=null){
 const next={...world,roads:world.roads.map(r=>({...r}))},id=road[key],r=next.roads.find(item=>item.id===road.id);
 if(bank===null)rotateRoadNode(next,id,angle);else setNodeBank(next,r,key,bank);
 return {next,r,affected:next.roads.filter(item=>item.a===id||item.b===id)};
}
function pitchedRoadState(road,key,angle){
 const next={...world,roads:world.roads.map(r=>({...r}))},r=next.roads.find(item=>item.id===road.id);
 return {next,r,affected:tiltRoadNode(next,r,key,angle)};
}
function commitRoadGeometry({next,affected},manualGrade=false){
 const targets=view.groundTargets();
 for(const item of affected){
  if(manualGrade){item.drape=false;item.manualGrade=true;continue;}
  if(!view.rockport.session||item.manualGrade||profiles[item.type][3])continue;
  const input={a:{id:item.a,p:next.nodes[item.a]},b:{id:item.b,p:next.nodes[item.b]},c1:item.c1,c2:item.c2};
  const fitted=fitRoads([input],item.type,0,(x,z,y)=>view.surfaceAt(x,z,y,targets));
  if(!fitted){notify('編集後の道路の下に連続した地表がありません');highlight();return;}
  item.groundProfile=fitted[0].groundProfile;
 }
 edit(()=>{world=next;connectCrossings(world,affected);});
}
function commitRoadRotation(road,key,angle){commitRoadGeometry(rotatedRoadState(road,key,angle));}
function previewRoadState({next,r,affected},point){
 view.overlayClear();view.previewRoadDrag(next,affected);
 const points=controls(next,r).map((p,i)=>({p,key:['a','c1','c2','b'][i],label:['始','1','2','終'][i]}));
 view.line(points.map(item=>item.p),'#f7dfa2');drawGizmo(point,points);
}
function dragGizmo(d,e,commit){
 const values=gizmo.delta(d,e),road=gizmoRoad();
 if(commit&&(d.kind==='move'?Math.hypot(...values)<.005:Math.abs(values)<.001))return;
 const edge=carpSelected();
 if(selected?.kind==='native'&&d.kind==='move'){
  const p=d.pivot.map((v,i)=>v+values[i]);
  if(commit)moveCarpNode(selected.id,p);
  else{
   const next=carpDragWorld();applyCarpNode(next,selected.id,p);
   const point=nodeAt(next,native,selected.id);
   view.previewCarpDrag(next,carpNodeEdges(selected.id));drawGizmo(point);
   view.overlayClear();view.ring(point,Math.max(2,view.span*.008));
  }
  return;
 }
 if(edge&&d.kind==='move'){
  const anchor=['a','c1','c2','b'].indexOf(carpAnchor),p=d.pivot.map((v,i)=>v+values[i]);
  if(commit){setCarpPosition(edge,carpAnchor,p);return;}
  const next=carpDragWorld();applyCarpPosition(next,edge,carpAnchor,p);
  const changed=edge.kind==='carpEdge'?edgeAt(next,native,edge.id):draftEdge(next,native,next.carpDrafts.find(r=>r.id===edge.id));
  const affected=anchor===0||anchor===3?carpNodeEdges(edge[carpAnchor]):path=>path.kind===edge.kind&&path.id===edge.id;
  view.previewCarpDrag(next,affected);
  view.overlayClear();view.line(curvePoints(changed),'#ffdf94');
  const control=changed.control;
  const anchors=control.map((q,i)=>({p:q,key:['a','c1','c2','b'][i],label:['始','1','2','終'][i]}));
  drawGizmo(control[anchor],native?.speeds.length&&edge.kind==='carpEdge'?[anchors[0],anchors[3]]:anchors);return;
 }
 if(road){
  if(d.kind==='rotate'){
   if(d.axis===1){
    const state=rotatedRoadState(road,roadAnchor,values);
    if(commit)commitRoadGeometry(state);else previewRoadState(state,d.pivot);
   }else if(d.axis===2){
    const state=pitchedRoadState(road,roadAnchor,values);
    if(commit)commitRoadGeometry(state);else previewRoadState(state,d.pivot);
   }else{
    const initial=road[roadAnchor==='a'?'bankStart':'bankEnd']??0;
    const bank=T.MathUtils.clamp(initial-T.MathUtils.radToDeg(values),-45,45);
    if(commit)edit(()=>setNodeBank(world,road,roadAnchor,bank));
    else previewRoadState(rotatedRoadState(road,roadAnchor,0,bank),d.pivot);
   }
   return;
  }
  const p=d.pivot.map((value,i)=>value+values[i]),vertical=d.axis===1;
  if(commit&&!vertical&&!freeRoad&&view.rockport.session&&road.groundProfile&&['a','b'].includes(roadAnchor)){
   const y=view.surfaceAt(p[0],p[2],p[1]);
   if(y===null){notify('ノードの移動先に地表がありません');highlight();return;}
   p[1]=y;
  }
  const state=movedRoadState(road,roadAnchor,p);
  if(commit)commitRoadGeometry(state,vertical||freeRoad);else previewRoadState(state,p);
  return;
 }
 const translation=d.kind==='move'?values:[0,0,0],angles=[0,0,0];
 if(d.kind==='rotate')angles[d.axis]=values;
 if(commit){transformSelection(translation,angles);return;}
 view.overlayClear();
 const matrix=editTransform(d.pivot,translation,angles);
 const apply=p=>new T.Vector3(...p).applyMatrix4(matrix).toArray();
 view.previewObjectDrag(matrix,selectionItems().filter(item=>item.kind==='meshPart'));
 view.previewGroundDrag(matrix,new Set(selectedPatches().map(patch=>patch.id)));
 if(d.kind==='rotate'){
  const i=(d.axis+1)%3,marker=[...d.pivot];marker[i]+=d.meters*50;
  view.line([d.pivot,apply(marker)],'#faf7e9');
 }
 drawGizmo(apply(d.pivot));
}
function highlight(){
 drawGizmo();
 view.overlayClear();
 if(tab==='contacts'){
  view.nativeContacts.update(world.nativeContacts,contactFaces,nativeContact?.id);
  showRoadContacts(view,new Set(world.roads.filter(r=>profiles[r.type]?.[3]==='fence').map(r=>r.id)),contactFaces);
  for(const entry of placedContacts(view)){
   if(contactFaces!=='all'&&entry.kind!==contactFaces)continue;
   view.outlineTriangles(entry.triangles,entry.id===contactId?'#ffe2a2':entry.kind==='wall'?'#e99e68':'#88dc9a',true);
  }
  if(contactPoints.length){
   view.line(contactPoints,'#a2eedc');
   for(const point of contactPoints)view.ring(point,Math.max(.08,view.span*.005),'#a2eedc');
   try{
    const triangles=contactTriangles(contactDraft());
    if(triangles.length)view.outlineTriangles(triangles,'#a2eedc',true);
   }catch{/* The creation panel reports the engine error. */}
  }
  return;
 }
 if(tab==='carp'&&trafficZone>=0&&native?.trafficZones?.[trafficZone]){
  const ring=native.trafficZones[trafficZone].ring;
  const pts=ring.map(p=>[p[0],view.focus.y+.35,p[2]]);
  view.line([...pts,pts[0]],'#f7aa55');
 }
 if(!selected)return;
 if(selected.kind==='criterionLane'){
  const lane=criterionLanes(native)[selected.id];
  if(lane)view.line(lane.points,'#ffdf94');
  return;
 }
 const edge=carpSelected();if(edge){view.line(curvePoints(edge),'#ffdf94');return;}
 if(selected.kind==='junction'){const p=world.nodes[selected.id];if(p)view.ring(p,Math.max(3,view.span*.013),'#ffdf93');return;}
 for(const patch of selectedPatches()){
  const matrix=patchTransform(patch),points=patchOutline(patch).map(([x,z],i)=>
   new T.Vector3(x,terrainAt(world,x,z,patch,patch.heights?.[i])+.08,z).applyMatrix4(matrix).toArray());
  view.line([...points,points[0]],'#ffdf93');
 }
 if(selected.kind==='groundPatch')return;
 if(selected.kind==='native'){view.ring(view.nativePoint(selected.id),Math.max(2,view.span*.008));return;}
 if(selected.kind==='path'){view.line(world.paths[selected.id],'#ffe3a0');return;}
 if(['meshPart','multi','group'].includes(selected.kind)){
  const items=selectionItems();
  for(const item of items)if(item.kind==='meshPart')view.outlineTriangles(view.meshEdges(item));
  if(view.backdropRange)for(const {mesh,draw,limits} of selectedBackdropDraws(items)){
   if(!limits||!draw?.bounds||limits.max!==null&&limits.max<limits.min)continue;
   mesh.updateWorldMatrix(true,false);
   const boundary=distance=>rangeBoundary(draw.bounds,distance).map(point=>
    new T.Vector3(...point).applyMatrix4(mesh.matrixWorld).toArray());
   view.line(boundary(limits.min),'#ffb164');
   if(limits.max!==null)view.line(boundary(limits.max),'#58e4fa');
  }
  for(const obj of selectionObjects())view.ring(obj.p,Math.max(...(footprints[obj.type]??[8]))*.62*obj.scale,'#a6ef9b');
  return;
 }
 if(selected.kind==='object'){const o=world.objects.find(o=>o.id===selected.id);if(o)view.ring(o.p,Math.max(...(footprints[o.type]??[8]))*.58*o.scale);return;}
 const r=world.roads.find(r=>r.id===selected.id);if(!r)return;const c=controls(world,r);
 view.line(Array.from({length:40},(_,i)=>roadPosition(world,r,i/39,c)));view.line(c,'#f7dfa2');
}
function preview(e){
 pointerXY=e;
 if(view.rockport.gamePreview)return;
 if(tab==='carp'){previewCarp(e);return;}
 if(tab==='agent'){
  if(apiDraft&&apiCorner){const pt=scopePoint(e);view.showScope(pt?scopeBounds(apiCorner,pt):apiScope);}
  return;
 }
 if(tab==='junctions'){
  const id=view.pickJunction(e);highlight();
  if(id&&selected?.id!==id)view.ring(world.nodes[id],Math.max(3,view.span*.013));return;
 }
 const p=editorPoint(e);
 if(tab==='assemblies'&&wholeWorldChoice){
  if(p)view.previewLinkedWorld(wholeWorldChoice,p,rotation);
  else view.hideWorldPreview();
  updateMap();
 }
 if(!p){lastPoint=null;measure.hidden=true;if(tab||moving)highlight();return;}lastPoint=p;
 $('#coord').textContent='X '+p[0].toFixed(1)+'　Y '+p[1].toFixed(1)+'　Z '+p[2].toFixed(1);
 if(tab==='contacts'||tab==='assemblies'&&wholeWorldChoice)return;
 measure.hidden=true;if(!tab&&!moving)return;
 view.overlayClear();
 if(tab==='assemblies'){
  if(assemblyChoice)view.ghostObject('assembly-'+assemblyChoice,p,rotation,1);
  return;
 }
 const tip=t=>{measure.textContent=statusText(t);measure.style.left=Math.min(innerWidth-165,e.clientX+18)+'px';measure.style.top=Math.max(8,e.clientY-40)+'px';measure.hidden=false;};
 if(moving){if(!['pickNative','groupMembers'].includes(moving.kind))view.ring(p,2);return;}
 if(roadBuilder()){
  if(mode==='replace'){
   const hit=closestRoad(world,p);
   if(hit&&hit.d<hit.r.lanes*hit.r.laneWidth/2+3)view.overlay.add(roadMesh(world,hit.r,true));
   return;
  }
  const end=aimedRoadPoint(p,e);if(!end)return;view.ring(end.p,end.snapped?3.4:2.6,end.snapped?'#ffdf93':'#b6eff5');
  if(end.snapped&&!draft.length)tip('スナップ · '+end.snapped);
  if(draft.length){
   const points=[...draft,end],segments=roadSegments(points);
   if(!segments.length)return;
   if(mode==='grid'&&segments.length>1){
    for(const {a,b} of segments)view.line([a.p,b.p]);
    tip(segments.length+' 区間');return;
   }
   const c=segments.map(({a,b,c1,c2})=>{
    const r={type:active(),a:'from',b:'to',id:'preview',lanes:profiles[active()][0],laneWidth:profiles[active()][1],wallHeight,tint:wallTint,facing:wallFacing,markings:active()!=='footpath',c1,c2,finish,smoothJoin:mode==='continuous'};
    const w={nodes:{from:a.p,to:b.p}};
    view.overlay.add(roadMesh(w,r,true));return controls(w,r);
   })[0];
   if(draft.length>1)view.line(points.map(point=>point.p),'#f3e2ad');
   let len=0,prev=c[0];for(let i=1;i<=24;i++){const q=cubic(c,i/24);len+=length3(q,prev);prev=q;}
   const grade=(end.p[1]-c[0][1])/Math.max(.01,distance(c[0],end.p))*100;
   const start=draft[0],near=start.id?world.roads.find(existing=>existing.a===start.id||existing.b===start.id):world.roads.find(existing=>existing.id===start.road);
   let angle=Math.atan2(end.p[2]-c[0][2],end.p[0]-c[0][0])*180/Math.PI,label='方位 ';
   if(near){
    const nc=controls(world,near),t=start.t??(near.a===start.id?0:1),pa=cubic(nc,Math.max(0,t-.015)),pb=cubic(nc,Math.min(1,t+.015));
    const ang=Math.atan2(pb[2]-pa[2],pb[0]-pa[0]);
    const pt=cubic(c,.05);angle=Math.acos(Math.cos(Math.atan2(pt[2]-c[0][2],pt[0]-c[0][0])-ang))*180/Math.PI;label='接続角 ';
    view.ring(start.p,Math.max(4,profiles[active()][0]*profiles[active()][1]));
   }
   tip(len.toFixed(1)+' m　'+grade.toFixed(1)+' %　'+label+Math.round(angle)+'°'+(end.snapped?'\nスナップ · '+end.snapped:''));
  }
 }else if(tab==='terrain'&&active()!=='water'){
  if(active()==='groundPatch'){
   if(terrainMode==='box'&&groundPoint){const [x,y,z]=groundPoint;view.line([groundPoint,[p[0],y,z],p,[x,p[1],p[2]],groundPoint]);}
   else if(terrainMode==='box')view.ring(p,2);
   else{
    const points=terrainDraftAt(p,e.shiftKey);
    if(points.length>1)view.line(points,'#ffdf93');
    if(points.length&&draft.length>=2)view.line([points.at(-1),points[0]],'#8fbfb1');
    if(points.length)view.ring(points.at(-1),Math.max(.8,view.span*.008));
   }
  }else if(active()==='slope'&&groundPoint){view.ring(p,radius);view.line([groundPoint.p,p]);}
  else if(groundBrush==='square'){
   const [x,y,z]=p,r=radius;view.line([[x-r,y,z-r],[x+r,y,z-r],[x+r,y,z+r],[x-r,y,z+r],[x-r,y,z-r]]);
  }else view.ring(p,radius);
 }
 else if(tab==='carp'){view.ring(p,2);if(draft.length)view.line([draft.at(-1).p,p]);}
 else if(tab==='trees'&&assetPlacement==='roadside'){
  const hit=closestRoad(world,p);
  if(hit&&hit.d<hit.r.lanes*hit.r.laneWidth/2+4)view.overlay.add(roadMesh(world,hit.r,true));
 }
 else if(['props','trees'].includes(tab)&&['line','curve'].includes(assetPlacement)&&draft.length){
  const points=[...draft.map(value=>value.p),p];
  for(const at of linePlacements(points,assetSpacing))view.ring(at,1.3);
  view.line(points);
 }
 else if(tab!=='settings'&&tab){const type=active(),pose=objPose(p,type,e.altKey);if(!pose)return;
  const {p:pos,rot}=pose,clash=occupied(type,pos,rot);view.ghostObject(type,pos,rot,scale,clash);
  if(tab==='buildings'){const corners=footprint(type,pos,rot,scale);view.line([...corners,corners[0]],clash?'#ff976d':'#c6f6dc');if(clash)tip('建物の敷地が重なっています');}
 }
 view.invalidate();
}
function applyClick(e){
 if(view.rockport.gamePreview)return;
 if(materialPicking){sampleMaterial(e);return;}
 if(tab==='carp'){applyCarp(e);return;}
 if(tab==='contacts'){selectContact(e);return;}
 if(tab==='agent'){pickScope(e);return;}
 if(tab==='junctions'){
  const id=view.pickJunction(e);
  selected=id?{kind:'junction',id}:null;panels();highlight();
  if(!id)notify('3 本以上の道路がつながった交差点をクリックしてください');
  return;
 }
 const raw=editorPoint(e);
 if(moving?.kind==='pickNative'){moving=null;selected=nativePick(e);panels();highlight();return;}
 if(moving&&moving.kind!=='groupMembers'){const m=moving;moving=null;
  if(!raw){moving=m;notify('配置先の地表をクリックしてください');return;}
  const p=[...raw];
  if(m.kind==='selectionMove'){
   const center=selectionCenter();
   if(center)transformSelection(p.map((value,k)=>value-center[k]));
   return;
  }
  edit(()=>{if(m.kind==='object'){const o=world.objects.find(o=>o.id===m.id);o.p=p;}
   if(m.kind==='native'){p[1]=view.nativePoint(m.id)[1];world.nativeEdits[m.id]=p;}
  });return;
 }
 if(!tab){
  let item=view.pick(e,meshMode,editableMembers());
  if(item?.kind==='road'){
   const p=view.roadSurfacePoint(e)?.p;
   if(p)item.roadT=closestRoad(world,p,{filter:r=>r.id===item.id})?.t;
  }
  if(!item&&meshMode==='model'){notify(view.selectionError??'この位置の単一モデルを識別できません。別の面を選択してください。');return;}
  if(!item&&!groupEdit)item=nativePick(e);
  if(!item&&!groupEdit&&raw)for(let i=0;i<world.paths.length;i++)
   if(world.paths[i].some(point=>distance(point,raw)<4)){item={kind:'path',id:i};break;}
  setSelection(item,e.shiftKey||e.ctrlKey||e.metaKey||moving?.kind==='groupMembers',e.altKey||meshMode!=='draw');
  panels();highlight();return;
 }
 if(['settings','game-export','map-export'].includes(tab))return;
 if(tab==='assemblies'){
  if(wholeWorldChoice){if(raw)placeWholeWorld(raw);return;}
  const entry=assemblies.find(item=>item.id===assemblyChoice);
  if(!entry){notify('配置するアセンブリを選んでください');return;}
  if(!raw)return;
  const id='assembly-'+entry.id;
  edit(()=>{
   world.models={...world.models,[id]:{name:entry.name,data:entry.id,format:'assembly'}};
   const placed=place(world,id,raw,rotation);
   assemblyHeightKey='object:'+placed.id;
  });
  return;
 }
 if(!raw){notify('この位置に配置できる地表がありません。地表が読み込まれてから指定してください。');return;}
 if(roadBuilder()){
  if(mode==='replace'){
   const hit=closestRoad(world,raw);
  if(!hit||hit.d>rowDimensions(hit.r,hit.t).extent+3)return;
   edit(()=>{
    const r=hit.r;const [lanes,width,back,structure]=profiles[active()];
    Object.assign(r,{type:active(),lanes,laneWidth:width,backward:back,forward:lanes-back,finish,
     drape:world.landscape!=='source'&&!structure});
    delete r.sections;
   });
   return;
  }
  const end=aimedRoadPoint(raw,e);
  if(!end){notify('スナップ先に地表がありません');return;}
  if(mode==='continuous'&&!draft.length&&end.id){
   const touching=world.roads.filter(r=>profiles[r.type][3]!=='fence'&&(r.a===end.id||r.b===end.id));
   if(touching.length===1){const r=touching[0];end.tangent=roadEndTangent(world,r,r.a===end.id?'a':'b');}
  }
  if(drawingPlaneTool()&&!draft.length)setDrawingHeight(end.p[1]-elevation);
  if(draft.length<(tab==='linear'&&roadsideLock?1:requiredPoints(mode)-1)){draft.push(end);panels();return;}
  let segments=roadSegments([...draft,end]);
  if(!segments.length)return;
  if(!freeRoad&&!roadsideLock&&(view.rockport.session||elevation!==0)){
   const targets=view.groundTargets();
   segments=fitRoads(segments,active(),elevation,(x,z,y)=>view.surfaceAt(x,z,y,targets));
   if(!segments){notify('道路の下に連続した地表がありません。位置を変更するか、橋梁をお使いください。');return;}
  }
  let created,endId,endPoint,tangent;edit(()=>{
   created=createRoads(segments,active());endId=created[0]?.b;endPoint=world.nodes[endId];
   if(created[0])tangent=roadEndTangent(world,created[0],'b');
   connectCrossings(world,created);
   if(endPoint&&!world.nodes[endId])endId=Object.keys(world.nodes).find(id=>length3(world.nodes[id],endPoint)<.06);
  });
  if(tab==='linear'&&roadsideLock){draft=[end];hint();return;}
  draft=mode==='grid'||!endId?[]:[{id:endId,p:world.nodes[endId],tangent}];if(!draft.length)placementHeight=null;hint();
 }else if(tab==='terrain'&&active()==='groundPatch'){
  if(terrainMode==='box'){
   if(!groundPoint){groundPoint=raw;setDrawingHeight(raw[1]);panels();return;}
   const [a,b]=[groundPoint,raw];try{commitTerrain([a,[b[0],a[1],a[2]],b,[a[0],b[1],b[2]]]);}catch(err){notify(err.message);}
  }else{
   const points=terrainDraftAt(raw,e.shiftKey);
   if(points.length===draft.length){notify('輪郭の端と接続する道路を選んでください');return;}
   const end=points.at(-1);
   if(terrainMode!=='road'&&draft.length>=3&&distance(end,draft[0])<Math.min(6,Math.max(1,view.span*.012))){finishTerrain();return;}
   if(!draft.length)setDrawingHeight(end[1]);
   draft=points;panels();
  }
 }else if(tab==='terrain'&&active()==='slope'){
  const hit=editableGround(e);if(!hit){notify('新規地面を造成してから勾配を指定してください');return;}
  if(!groundPoint){groundPoint=hit;hint();return;}
  if(groundPoint.patch!==hit.patch){notify('同じ地面の上で勾配の終点を指定してください');return;}
  const first=groundPoint;
  groundPoint=null;edit(()=>world.strokes.push({...strokeFor('slope',first.p,first.patch,first.p[1]),end:hit.p}));
 }else if(tab==='trees'&&assetPlacement==='roadside'){
  const hit=closestRoad(world,raw);
  if(hit&&hit.d<hit.r.lanes*hit.r.laneWidth/2+4)
   edit(()=>hit.r.plants={type:active(),spacing:assetSpacing,size:scale,sides:roadside});
 }else if(['props','trees'].includes(tab)&&['line','curve'].includes(assetPlacement)){
  const p=[...raw];
  if(draft.length<(assetPlacement==='curve'?2:1)){draft.push({p});return;}
  const points=linePlacements([...draft.map(value=>value.p),p],assetSpacing);
  const targets=view.groundTargets();
  const supported=points.flatMap(point=>{
   const y=view.surfaceAt(point[0],point[2],point[1],targets);
   return y===null?[]:[[point[0],y,point[2]]];
  });
  if(!supported.length){notify('配置範囲に地表がありません');return;}
  edit(()=>{for(const point of supported)place(world,active(),point,rotation,scale);});
  if(supported.length<points.length)notify('地表のある位置に '+supported.length+' 件を配置しました');
  draft=[];
 }else if(tab!=='terrain'||active()==='water'){
  const type=active(),pose=objPose(raw,type,e.altKey);
  if(!pose){notify('沿道の配置先に地表がありません');return;}
  if(occupied(type,pose.p,pose.rot)){notify('建物の敷地が重なっています');return;}
  edit(()=>place(world,type,pose.p,pose.rot,scale));
 }
}
function editableGround(e){
 const hit=view.terrainHit(e);
 if(!hit)return null;
 const first=view.groundPoint(e);
 if(first&&length3(first,hit.point.toArray())>.15)return null;
 const patch=world.groundPatches.find(p=>p.id===hit.object.userData.patch);
 return {p:hit.point.applyMatrix4(patchTransform(patch??{}).invert()).toArray(),patch:hit.object.userData.patch};
}
function strokeFor(kind,p,patch,height){
 return {kind,x:p[0],z:p[2],height,radius,strength,patch,shape:groundBrush};
}
function brush(e){
 const hit=editableGround(e);if(!hit)return;
 const {p,patch}=hit;
 if(brushing!==true&&brushing.patch===patch&&distance(brushing.p,p)<Math.max(.5,radius*.25))return;
 if(brushing===true)remember();
 let height=target;
 if(active()==='smooth'){
  const surface=world.groundPatches.find(layer=>layer.id===patch);
  height=[0,1,2,3].reduce((sum,i)=>{
   const theta=i*Math.PI/2;
   const x=p[0]+Math.cos(theta)*radius*.6,z=p[2]+Math.sin(theta)*radius*.6;
   return sum+terrainAt(world,x,z,surface);
  },p[1])/5;
 }
 world.strokes.push(strokeFor(active(),p,patch,height));brushing=hit;
 view.land(world,native);view.invalidate();setDirty(true);
}
viewport.onpointerdown=e=>{
 if(busy)return;viewport.focus();viewport.setPointerCapture(e.pointerId);
 if(view.rockport.gamePreview&&e.button===0)return;
 const target=e.button===0&&!e.shiftKey&&!materialPicking&&gizmo.hit(e);
 if(target){
  if(target.kind==='anchor'){if(carpSelected())carpAnchor=target.key;else chooseRoadAnchor(target.key);panels();highlight();return;}
  drag={gizmo:gizmo.start(target,e),pointer:e.pointerId};
  if(!gizmoRoad())view.beginObjectDrag(selectionObjects());
  return;
 }
 drag={x:e.clientX,y:e.clientY,startX:e.clientX,startY:e.clientY,button:e.button,moved:false,box:!tab&&e.button===0&&e.shiftKey};
 if(e.button===0&&terrainBrush()){
  if(e.altKey){const hit=editableGround(e);if(hit){target=hit.p[1];panels();}drag=null;return;}
  if(!editableGround(e)){notify('地形ブラシは造成した地面の上で使えます');drag=null;return;}
  brushing=true;brush(e);
 }
};
viewport.onpointermove=e=>{
 if(busy)return;
 if(drag?.gizmo){dragGizmo(drag.gizmo,e,false);return;}
 if(drag){const dx=e.clientX-drag.x,dy=e.clientY-drag.y;drag.x=e.clientX;drag.y=e.clientY;drag.moved||=Math.hypot(e.clientX-drag.startX,e.clientY-drag.startY)>3;
  if(drag.button===2){if(drag.moved)view.pan(dx,dy);return;}
  if(drag.button===1){view.yaw-=dx*.007;view.pitch=T.MathUtils.clamp(view.pitch+dy*.006,.26,1.56);view.cameraUpdate();return;}
  if(drag.box&&drag.moved){
   const box=$('#box-select'),left=Math.min(drag.startX,e.clientX),top=Math.min(drag.startY,e.clientY);
   Object.assign(box.style,{left:left+'px',top:top+'px',width:Math.abs(e.clientX-drag.startX)+'px',height:Math.abs(e.clientY-drag.startY)+'px'});
   box.hidden=false;return;
  }
  if(brushing)brush(e);
 }preview(e);
};
viewport.onpointerup=e=>{const d=drag;drag=null;if(!d)return;
 if(d.gizmo){view.endObjectDrag();dragGizmo(d.gizmo,e,true);view.endCarpDrag();highlight();return;}
 if(brushing){brushing=false;sync();return;}
 if(d.box&&d.moved){
  $('#box-select').hidden=true;
  const x0=Math.min(d.startX,e.clientX),x1=Math.max(d.startX,e.clientX),y0=Math.min(d.startY,e.clientY),y1=Math.max(d.startY,e.clientY);
  extendBoxSelection(view.selectBox(x0,y0,x1,y1,meshMode,editableMembers()));
  panels();highlight();return;
 }
 if(!d.moved&&d.button===2){const sampling=materialPicking,placing=wholeWorldChoice;cancel();if(sampling)refreshMaterialSelection();if(placing)panels();hint();return;}if(!d.moved&&d.button===0){applyClick(e);preview(e);}
};
viewport.onpointercancel=()=>{drag=null;view.endObjectDrag();view.endCarpDrag();$('#box-select').hidden=true;if(brushing){brushing=false;sync();}else highlight();};
viewport.oncontextmenu=e=>e.preventDefault();viewport.onwheel=e=>{e.preventDefault();view.zoom(Math.exp(Math.sign(e.deltaY)*.13));preview(e);};
viewport.onpointerleave=()=>{if(view.worldPreview){view.hideWorldPreview();updateMap();}if(!drag){measure.hidden=true;highlight();}};
function removeSelected(){if(!selected||['native','carpEdge','criterionLane'].includes(selected.kind))return;
 if(selected.kind==='carpDraft'){
  const id=selected.id;selected=null;edit(()=>world.carpDrafts=world.carpDrafts.filter(r=>r.id!==id));return;
 }
 const s=selected,items=selectionItems();selected=null;
 edit(()=>{
  const objectIds=new Set(items.filter(item=>item.kind==='object').map(item=>item.id));
  const removedKeys=new Set(items.map(selectionKey));
  const patches=new Set(items.filter(item=>item.kind==='groundPatch').map(item=>item.id));
  world.groundPatches=world.groundPatches.filter(p=>!patches.has(p.id));
  world.strokes=world.strokes.filter(s=>!patches.has(s.patch));
  world.objects=world.objects.filter(o=>!objectIds.has(o.id));
  for(const item of items.filter(item=>item.kind==='meshPart'))world.meshPatches.push({key:item.key,faces:item.faces,remove:true});
  for(const group of world.groups)group.items=group.items.filter(item=>!removedKeys.has(selectionKey(item)));
  world.groups=world.groups.filter(group=>group.items.length>0);
  const pathIds=new Set(items.filter(item=>item.kind==='path').map(item=>item.id));
  world.paths=world.paths.filter((_,i)=>!pathIds.has(i));
  const roadIds=new Set(items.filter(item=>item.kind==='road').map(item=>item.id));
  if(roadIds.size){world.roads=world.roads.filter(r=>!roadIds.has(r.id));const used=new Set(world.roads.flatMap(r=>[r.a,r.b]));for(const id of Object.keys(world.nodes))if(!used.has(id))delete world.nodes[id];}
 });
}
async function hydrateWorld(w,localFiles=null){
 for(const [id,m] of Object.entries(w.models)){
  if(view.custom.has(id))continue;
  if(m.format==='assembly'){await loadAssembly(id,m.data);continue;}
  if(localFiles&&m.game&&id.startsWith('game-'+m.game+'-')){
   if(!localFiles[m.game])throw Error(t('参照元のゲームが選択されていません。')+' '+m.game+' · '+m.name);
   let catalog=gameLibraries.get(m.game);
   if(!catalog){catalog=await host('gameAssets',m.game);gameLibraries.set(m.game,catalog);}
   const asset=catalog.assets.find(a=>'game-'+m.game+'-'+a.hash===id);
   if(!asset)throw Error(t('ローカルのゲームにアセットが見つかりません。')+' '+m.name);
   const mesh=await loadGameAsset(host,catalog.token,asset.hash);
   try{await view.decodeModel(id,await view.encodeModel(mesh));}
   finally{disposeGameAsset(mesh);}
  }else await view.decodeModel(id,m.data,m.format);
 }
 for(const item of w.worldAssemblies){
  if(localFiles){
   if(!localFiles[item.game])throw Error(t('参照元のゲームが選択されていません。')+' '+item.name);
   const ref=await loadWholeWorld({game:item.game,file:localFiles[item.game]});
   item.file=ref.file;item.bytes=ref.bytes;
  }else{
   const ref=await loadWholeWorld(item);
   if(ref.file!==item.file)view.linkedSources.set(item.file,ref);
  }
 }
}
async function refreshLayerWorld(){
 projectLayers.flush(world);
 const owned=availableGames();
 const w=validate(projectLayers.materialize(owned));
 await hydrateWorld(w);
 if(!projectLayers.layers.some(l=>l.id===projectLayers.active&&eligible(l,owned)))projectLayers.active=null;
 if(!projectLayers.layers.some(l=>l.id===highlightLayer&&eligible(l,owned)))highlightLayer=null;
 world=w;projectLayers.checkpoint(w);past=[];future=[];selected=null;groupEdit=null;cancel();sync();
}
function switchLayer(id){
 if(!projectLayers||projectLayers.active===id)return;
 if(id&&!projectLayers.layers.some(l=>l.id===id&&eligible(l,availableGames())))return;
 projectLayers.flush(world);projectLayers.active=id;past=[];future=[];panels();viewport.focus();
}
function renderChangeDock(){
 const dock=$('#change-dock'),layers=projectLayers?.layers??[];
 dock.hidden=!layers.length||view.rockport.gamePreview;
 dock.replaceChildren();if(dock.hidden)return;
 const heading=el('header'),add=iconButton('plus','変更レイヤーを追加',()=>task(()=>configureLayer(null)));
 heading.append(el('strong','変更レイヤー'),add);dock.append(heading);
 const list=el('div','','change-list'),owned=availableGames();
 for(const layer of [{id:null,name:t('共通の編集'),games:[]},...layers]){
  const b=button('',()=>switchLayer(layer.id));
  b.textContent=layer.name;b.disabled=!eligible(layer,owned);
  b.title=b.disabled?t('条件未達')+' · '+layer.games.join(' + '):layer.name;
  b.setAttribute('aria-pressed',String(projectLayers.active===layer.id));list.append(b);
 }
 dock.append(list);
}
new ResizeObserver(()=>{
 const bottom=$('.navigator').getBoundingClientRect().bottom;
 $('#change-dock').style.setProperty('--change-dock-top',(bottom+8)+'px');
}).observe($('.navigator'));
async function configureLayer(id){
  const layers=projectLayers?.layers??[],owned=availableGames();
  const layer=layers.find(l=>l.id===id),res=await layerOptions(layer,games,!projectLayers);
  if(!res)return;
  const previous=projectLayers,previousActive=previous?.active;
  previous?.flush(world);
  const next=new ProjectLayers(previous?previous.document(world):(res.wrap?{...blank(world.name,world.landscape),floor:world.floor}:world));
  next.checkpoint(res.wrap?next.base:world);
  const item=layer?next.layers.find(l=>l.id===id):{id:uid()};
  if(!layer)next.layers.push(item);
  item.name=res.name;item.games=res.games;
  if(res.wrap){next.active=item.id;next.flush(world);}
  next.active=eligible(item,owned)?item.id:previousActive??null;
  projectLayers=next;
  try{await refreshLayerWorld();}
  catch(e){projectLayers=previous;throw e;}
  layerMetaDirty=true;setDirty(true);panels();
}
function changeLayerPanel(panel){
 const layers=projectLayers?.layers??[],owned=availableGames();
 const selector=el('select');selector.ariaLabel=t('編集先レイヤー');selector.add(new Option(t('共通の編集'),''));
 for(const l of layers){
  const ready=eligible(l,owned),op=new Option(l.name+(ready?'':' · '+t('条件未達')),l.id);op.disabled=!ready;selector.add(op);
 }
 selector.value=projectLayers?.active??'';
 selector.onchange=()=>switchLayer(selector.value||null);
 row(panel,'編集先レイヤー',selector);
 panel.append(button('変更レイヤーを追加',()=>task(()=>configureLayer(null))));
 for(const l of layers){
  const editButton=button(l.name,()=>task(()=>configureLayer(l.id)));
  editButton.title=t('変更レイヤーの設定');panel.append(editButton);
  const requirements=l.games.map(id=>games.find(g=>g.id===id)?.name??id);
  panel.append(el('small',(requirements.join(' + ')||t('条件なし'))+' · '+(eligible(l,owned)?t('適用'):t('条件未達'))));
  if(eligible(l,owned))toggle(panel,'適用対象をハイライト',highlightLayer===l.id,on=>{
   highlightLayer=on?l.id:null;updateLayerHighlight();panels();
  });
 }
}
async function generateLocal(doc,info,options){
 const owned=new Set(Object.keys(options.files));
 const effective=validate(doc.materialize(owned));
 const baseEdits=effective.meshPatches.some(p=>!p.key.startsWith('object:')&&!p.key.startsWith('world:'))||Object.values(effective.nativeContacts).some(v=>!v.placement)||
  [effective.nativeEdits,effective.carpEdits,effective.carpProfiles,effective.carpTraffic,effective.routePositions,effective.routePermissions].some(v=>Object.keys(v).length)||effective.carpDrafts.length;
 if(baseEdits&&info.game&&info.game!==options.target)throw Error(t('既存ワールドの編集にはプロジェクトと同じベースゲームを選択してください。'));
 const pending=await host('localPrepare',options);
 let replacements=null;
 try{
  view.custom.clear();view.linkedSources.clear();gameLibraries.clear();view.assemblyGuides.clear();
  const {rockport,native:routes}=pending.payload;
  await hydrateWorld(effective,pending.files);
  reset(effective,routes,rockport);
  const mw=options.target==='mw',w2c=mw&&rockport?.w2c;
  const placements=world.worldAssemblies.filter(item=>!item.hidden);
  const placedWorlds=placements.map(item=>({id:item.id,game:item.game,file:item.file,bytes:item.bytes,position:item.p,
   pivot:item.pivot??view.linkedSources.get(item.file)?.pivot,rotation:item.rotation,scale:item.scale,
   contactEdits:Object.values(world.nativeContacts).filter(p=>p.placement===item.id)}));
  const editedObjects=new Set(world.meshPatches.filter(p=>p.key.startsWith('object:')).map(p=>p.key.split(':',3)[1]));
  const assemblies=mw?world.objects.filter(o=>!o.hidden&&world.models[o.type]?.format==='assembly').map(o=>({
   id:world.models[o.type].data,position:o.p,angles:[o.pitch??0,o.rotation,o.roll??0],scale:o.scale,separateVisual:editedObjects.has(o.id)})): [];
  const carp={nodes:world.nativeEdits,links:world.carpEdits,profiles:world.carpProfiles,traffic:world.carpTraffic,
   drafts:world.carpDrafts,routePositions:world.routePositions,routePermissions:world.routePermissions};
  const hasCarp=Object.values(carp).some(v=>Object.keys(v).length);
  const nativeContacts=Object.values(world.nativeContacts).filter(p=>!p.placement);
  if(nativeContacts.length&&(!w2c||nativeContacts.some(p=>p.bank!==rockport.contactBanks?.[0])))throw Error(t('このベースゲームでは既設接触面の変更を書き出せません。'));
  replacements=await localMeshEdits(view,host,options.target,placedWorlds);
  const {removedWorldFaces}=replacements;
  const scene=await meshPayload(null,mw?(w2c&&!placedWorlds.length?'w2c-addon':true):'ug2',replacements.group,editedObjects);
  const contacts=w2c&&!placedWorlds.length?placedContacts(view).map(({kind,triangles,surface})=>({kind,triangles,surface})):null;
  if(!mw&&placedWorlds.length&&(scene||hasCarp||placedWorlds.length!==1||placedWorlds[0].game!=='carbon'))
   throw Error(t('UG2のワールド配置出力はパルモント単独の試験データに対応しています。'));
  view.syncLinkedWorlds([]);view.openRockport(null);
  return await host('localFinish',{scene,assemblies,placedWorlds,contacts,nativeContacts,removedWorldFaces,carp:hasCarp?carp:null});
 }finally{replacements?.dispose();view.syncLinkedWorlds([]);view.openRockport(null);await host('localCancel');}
}

function canReplace(){return !dirty||confirm(t('現在の変更を保存せず、別のプロジェクトを開きますか？'));}
function reset(w,n,rockport=null,layers=null){
 if(w.projectSetup?.targetGame)exportTarget=w.projectSetup.targetGame;
 w.modelClassifications=mergeClassifications(w.modelClassifications??[],baseClassificationRules);
 projectLayers=layers;layerMetaDirty=false;highlightLayer=null;layers?.checkpoint(w);
 world=w;native=n;past=[];future=[];selected=null;groupEdit=null;trafficZone=-1;apiScope=null;apiRevision++;cancel();tab=rockport?null:n?'carp':'roads';
 contactMode='inspect';contactPoints=[];contactId=null;nativeContact=null;
 wholeWorldHeight=0;
 wholeWorldChoice=null;assemblyChoice=null;assemblyHeightKey=null;
 chosen=rockport?{terrain:'water'}:{};
 mode='straight';assetPlacement='single';elevation=0;rotation=0;scale=1;
 view.rockport.gamePreview=false;document.body.classList.remove('game-view');$('#game-view-state').hidden=true;
 view.openRockport(rockport);applyLighting();updateLayers();sync();view.zoning(drawGrid&&!n);
 if(rockport){
  const places=rockport.sections.filter(s=>s.id>=0&&!s.backdrop&&Math.hypot(s.x,s.z)>1);
  const first=rockport.worldPort?places.filter(s=>Math.hypot(s.x-1580,s.z+2258)<350)
   .sort((a,b)=>b.count-a.count)[0]??places[0]:
   rockport.w2c?places.filter(s=>s.region==='W2CMWPublic'&&s.y<150&&s.y>-30&&Math.hypot(s.x,s.z)<4000)
   .sort((a,b)=>b.count-a.count)[0]??places[0]:rockport.carbon?places.filter(s=>Math.abs(s.y)<600&&Math.hypot(s.x,s.z)<15000)
   .map(s=>({s,score:places.reduce((n,p)=>n+(Math.hypot(s.x-p.x,s.z-p.z)<260?1:0),0)}))
   .sort((a,b)=>b.score-a.score||b.s.count-a.s.count)[0]?.s??places[0]:rockport.undercover?
   places.sort((a,b)=>b.count-a.count)[0]:
   rockport.sections.find(s=>s.name===(rockport.ug2?'A30':'A41'))??rockport.sections.find(s=>s.id>=0&&Math.hypot(s.x,s.z)>1);
  if(rockport.world&&rockport.sections.some(s=>s.id>=0&&Math.hypot(s.x-4000,s.z-560)<290))
   view.focusRockport(4000,560,310,67);
  else if(first){const positioned=rockport.worldPort||rockport.w2c||rockport.world||rockport.ug2||rockport.undercover||rockport.carbon||rockport.hpr||rockport.mw2012;
   view.focusRockport(first.x+(positioned?0:235),first.z-(positioned?0:45),rockport.w2c?390:310,
    positioned&&!rockport.w2c?first.y:null);
  }
 }else view.frame(w,n);
 workHeight=Math.round(view.focus.y*2)/2;
 target=workHeight;
 setDirty(false);savedDoc=JSON.stringify(world);
}
function openProject(operation,arg=null){return task(async()=>{
 if(!canReplace())return;
 const res=await host(typeof operation==='string'?operation:'open',arg);if(!res)return;
 const oldCustom=view.custom;view.custom=new Map();
 try{
  const name=res.name.replace(/\.[^.]+$/,'');let w,layers=null;
  if(res.scene){
   const doc=JSON.parse(res.scene);
   if(doc.changeLayers){games=await host('listGames');layers=new ProjectLayers(doc);}
   w=validate(layers?layers.materialize(availableGames()):doc);
  }
  else if(res.page){w=blank(name,'source');const id=uid(),p=await view.decodeModel(id,res.page,'w2p');w.models[id]={name,data:res.page,format:'w2p'};place(w,id,p);w.floor=p[1]-1;}
  else if(res.frs)w=validate(importFrs(res.frs,name));
  else{w=blank(res.rockport?(res.rockport.worldPort?'Rockport / Palmont · World → MW':res.rockport.w2c?'W2CtoMW · '+res.rockport.quality:res.rockport.undercover?'Tri-City Bay · Undercover':res.rockport.ug2?'Bayview · Underground 2':res.rockport.united?'Rockport / Palmont · United':res.rockport.world?'Rockport / Palmont · NFS World':res.rockport.hpr?'Seacrest County · Hot Pursuit Remastered':res.rockport.mw2012?'Fairhaven · Most Wanted (2012)':res.rockport.carbon?'Palmont · Carbon':'Rockport · Most Wanted'):name,'source');w.floor=res.native?res.native.nodes.reduce((m,p)=>Math.min(m,p[1]),Infinity)-3:0;}
  const unitedDirect=!res.scene&&res.rockport?.united;
  const unitedReplacement=Boolean(res.projectSetup&&arg?.startWorld?.game==='world-united');
  const omitSanJuan=unitedDirect||unitedReplacement?await chooseSanJuan():undefined;
  if(omitSanJuan===null){view.custom=oldCustom;await host('discardPending');return false;}
  if(unitedDirect)w.omitSanJuan=omitSanJuan;
  await hydrateWorld(w);
  if(res.projectSetup){
   w.projectSetup=res.projectSetup;exportTarget=res.projectSetup.targetGame;
   if(arg?.startWorld&&arg.startWorld.id!=='native'){
    const reference={...arg.startWorld,alignToBase:true};
    const source=await loadWholeWorld(reference);
    w.worldAssemblies.push({id:uid(),name:source.name,game:source.game,file:source.file,bytes:source.bytes,
     p:source.alignment,pivot:[0,0,0],rotation:0,scale:1,lockedBasis:true,variant:reference.variant,omitSanJuan:unitedReplacement?omitSanJuan:undefined});
    w.projectSetup.startWorld={game:source.game,file:source.file,variant:reference.variant};
    w.projectSetup.replaceBaseVisual=true;
   }
  }
  await host('accept');reset(w,res.native,res.rockport,layers);
  notify(res.rockport?(res.rockport.worldPort?'World → MW':res.rockport.w2c?'W2CtoMW '+res.rockport.quality+' / '+res.rockport.regions.join('・'):res.rockport.undercover?'Tri-City Bay':res.rockport.ug2?'Bayview':res.rockport.united?'World United':res.rockport.world?'NFS World':res.rockport.hpr?'Seacrest County':res.rockport.mw2012?'Fairhaven':res.rockport.carbon?'Palmont':'Rockport')+'を開きました · '+res.rockport.total+' 区画を索引化':
   res.frs?'FRS 読込完了 · 道路 '+w.roads.length+' 本 / 原本 '+res.frs.entries.length+' 項目を保持':
   res.native?res.native.game+' · '+res.native.nodes.length.toLocaleString()+' ノードを読込':res.name+' を開きました');
  return true;
 }catch(e){view.custom=oldCustom;await host('discardPending');throw e;}
});}
function newProject(){return task(async()=>{if(!canReplace())return;await host('new');view.custom.clear();reset(blank(t('無題のワールド')),null);return true;});}
function save(asNew){return task(async()=>{if(world.projectSetup)world.projectSetup={...world.projectSetup,targetGame:exportTarget,targetFile:games.find(g=>g.id===exportTarget)?.path??world.projectSetup.targetFile};const name=await host('save',{asNew,scene:projectLayers?.document(world)??world});if(name){layerMetaDirty=false;savedDoc=JSON.stringify(world);setDirty(false);notify(name+'.zlworld を保存しました');}});}
function addMesh(){return task(async()=>{const data=await host('mesh');if(!data)return;const id='mesh-'+uid();await view.decodeModel(id,data.data);edit(()=>{world.models={...world.models,[id]:data};chosen.buildings=id;});notify(data.name+' を地面に配置できます');});}
function importMapNg(){return task(async()=>{
 const files=await host('mapNg');if(!files?.length)return;
 const bytes=[...Object.values(world.models),...files].reduce((sum,entry)=>sum+entry.data.length,0);
 if(bytes>124*1024*1024)throw Error('プロジェクトに保存できる GLB の合計サイズを超えています');
 const models=[];
 try{
  for(const file of files){
   const id='mapng-'+uid();
   const position=await view.decodeModel(id,file.data,'mapng');
   models.push({id,position,file});
  }
 }catch(error){
  for(const {id} of models){disposeGameAsset(view.custom.get(id));view.custom.delete(id);}
  throw error;
 }
 edit(()=>{
  for(const {id,position,file} of models){
   world.models[id]={...file,format:'mapng',category:'buildings'};place(world,id,position);
  }
  tab=null;selected={kind:'object',id:world.objects.at(-1).id};
 });
 frameSelection();notify('MapNG の 3D モデルを '+models.length+' 件配置しました');
});}
async function meshPayload(selection,forGame=false,extra=null,editedObjects=null){const buffer=await view.exportGLB(selection,forGame,extra,editedObjects);if(!buffer)return null;let str='';for(let i=0;i<buffer.length;i+=16384)str+=String.fromCharCode(...buffer.subarray(i,i+16384));return btoa(str);}
function exportScene(selection){return task(async()=>{const file=await host('glb',await meshPayload(selection));if(file)notify(file+' を出力しました');});}
$('#page-export').onclose=()=>{const d=$('#page-export');if(d.returnValue!=='ok')return;d.returnValue='';task(async()=>{
 const form=d.querySelector('form');notify('Blender でワールド座標を変換します。',8000);
 const file=await host('w2p',{data:await meshPayload(selected),section:form.section.valueAsNumber,material:form.material.value.trim()});
 if(file)notify(file+' を出力しました');
});};
function exportNative(){return task(async()=>{const file=await host('native',{nodes:world.nativeEdits,links:world.carpEdits,profiles:world.carpProfiles,drafts:world.carpDrafts,traffic:world.carpTraffic,routePermissions:world.routePermissions,routePositions:world.routePositions});
 if(file)notify(file+' に経路の変更を書き出しました');});}
function selectTool(){tab=null;selected=null;groupEdit=null;cancel();materialGround=false;panels();view.zoning(false);drawGizmo();}
$('#select').onclick=selectTool;$('#project-menu').onclick=()=>setTab('settings');$('#undo').onclick=()=>undo();$('#redo').onclick=()=>undo(true);
$('#game-export').onclick=()=>setTab('game-export');
$('#game-open').onclick=()=>openProject('openGameFolder');
function projectToCitystate(){return task(async()=>{
 const items=selectionItems();
 if(!canProjectToCitystate(items))return;
 notify('CM用の投影ファイルを作成しています…',30000);
 const {bytes,missingTextures}=await exportCitystateProjection(view,items,world.name);
 const data=projectionBase64(bytes);
 let file;
 try{file=await host('saveCmProjection',{name:world.name,data});}
 catch(error){
  if(!['不明な操作です。','Unknown operation.'].includes(error.message))throw error;
  notify('ドキュメントの Citystate Metropolis/Projections にGLBを保存してください。',30000);
  file=await host('glb',data);
 }
 if(file)notify(t('{0} を保存しました。CMの「ZL World Projection」で投影できます。',file)+
  (missingTextures?' '+t('{0}件のテクスチャを単色で出力しました。',missingTextures):''),8500);
 else $('#notification').hidden=true;
});}
$('#project-cm').onclick=projectToCitystate;
$('#open').onclick=openProject;$('#save').onclick=()=>save(false);$('#zoom-in').onclick=()=>view.zoom(.8);$('#zoom-out').onclick=()=>view.zoom(1.25);
function frameWorld(){
 if(view.rockport.session){view.setLayer('carp',true);updateLayers();}
 view.frame(world,native);
}
$('#frame').onclick=frameWorld;$('#north').onclick=()=>{view.yaw=0;view.cameraUpdate();};
$('#projection').onclick=()=>$('#projection').setAttribute('aria-pressed',String(view.toggleProjection()));
$('#top-view').onclick=()=>{view.topView();$('#projection').setAttribute('aria-pressed','false');};
$('#game-preview').onclick=()=>{
 const enabled=!view.rockport.gamePreview;
 if(enabled)view.hideWorldPreview();
 view.setGamePreview(enabled);drawGizmo();updateLayers();renderChangeDock();
 document.body.classList.toggle('game-view',enabled);
 $('#game-view-state').hidden=!enabled;
 updateMap();
};
$('#game-launch').onclick=()=>task(async()=>{
 const executable=await host('launchGame');
 if(executable)notify(executable+' を起動しました');
});
setInterval(pollApi,420);
$('#help').onclick=()=>$('#guide').showModal();$('#guide button').onclick=()=>$('#guide').close();
const cameraKeys=new Set(['KeyW','KeyA','KeyS','KeyD','KeyQ','KeyE','ArrowUp','ArrowDown','ArrowLeft','ArrowRight','PageUp','PageDown','KeyZ','KeyX','ShiftLeft','ShiftRight']);
const cameraPressed=new Set();let cameraFrame=0,cameraTime=null;
function driveCamera(now){
 cameraFrame=0;
 const down=(...keys)=>Number(keys.some(key=>cameraPressed.has(key)));
 const x=down('KeyD','ArrowRight')-down('KeyA','ArrowLeft'),y=down('KeyX','PageUp')-down('KeyZ','PageDown');
 const z=down('KeyW','ArrowUp')-down('KeyS','ArrowDown'),turn=down('KeyQ')-down('KeyE');
 if(cameraTime!==null&&(x||y||z||turn))view.fly(x,y,z,turn,Math.min(.05,(now-cameraTime)/1000),down('ShiftLeft','ShiftRight'));
 cameraTime=now;
 if(cameraPressed.size)cameraFrame=requestAnimationFrame(driveCamera);else cameraTime=null;
}
window.addEventListener('keyup',e=>cameraPressed.delete(e.code));
window.addEventListener('blur',()=>cameraPressed.clear());
window.addEventListener('keydown',e=>{
 if(busy||document.querySelector('dialog[open]'))return;
 if(e.ctrlKey){const k=e.key.toLowerCase();if(['o','s','z','y'].includes(k)){if(['INPUT','SELECT'].includes(e.target.tagName)&&['z','y'].includes(k))return;e.preventDefault();if(k==='s')save(e.shiftKey);if(k==='o')openProject();if(k==='z')undo(e.shiftKey);if(k==='y')undo(true);return;}}
 if(!e.altKey&&!e.ctrlKey&&!e.metaKey&&!e.shiftKey&&['KeyG','KeyR'].includes(e.code)){
  const editing=e.target.closest('input,select,textarea,[contenteditable]');
  if((!editing||gizmoRoad()&&editing.matches('#floating-properties input[type=number]'))&&(gizmoRoad()||selectionCenter())){
   e.preventDefault();if(!e.repeat)setGizmoMode(e.code==='KeyG'||gizmoMode==='rotate'?'move':'rotate');return;
  }
 }
 if(e.target.closest('input,select,textarea,[contenteditable]'))return;
 if(e.ctrlKey&&e.shiftKey&&e.code==='KeyR'&&gizmoRoad()){e.preventDefault();if(!e.repeat)extendSelectedRoad();return;}
 if(e.ctrlKey&&!e.altKey&&e.code==='KeyD'&&canDuplicate()){e.preventDefault();if(!e.repeat)task(duplicateSelection);return;}
 if(!view.rockport.gamePreview&&drawingPlaneTool()&&!e.altKey&&!e.ctrlKey&&!e.metaKey&&['PageUp','PageDown'].includes(e.code)){
  e.preventDefault();const y=placementHeight??(pointerXY&&editorPoint(pointerXY)?.[1])??(tab==='terrain'?target:workHeight);
  setDrawingHeight(y+(e.code==='PageUp'?1:-1)*(e.shiftKey?5:.5));
  panels();if(pointerXY)preview(pointerXY);return;
 }
 if(tab==='contacts'&&e.key==='Enter'&&contactMode!=='inspect'){e.preventDefault();commitContact();return;}
 if(!e.altKey&&!e.ctrlKey&&!e.metaKey&&cameraKeys.has(e.code)){
  cameraPressed.add(e.code);if(!e.code.startsWith('Shift'))e.preventDefault();
  if(!cameraFrame)cameraFrame=requestAnimationFrame(driveCamera);
  return;
 }
 if(e.key==='Escape'&&tab==='contacts'&&contactPoints.length){contactPoints=[];panels();highlight();return;}
 if(e.key==='Escape'){if(draft.length||groundPoint||moving||materialPicking||drag?.gizmo||apiDraft){const sampling=materialPicking;cancel();if(sampling)refreshMaterialSelection();highlight();hint();}else if(groupEdit)toggleGroupEdit();else selectTool();}
 if(e.altKey&&e.key.toLowerCase()==='h'){e.preventDefault();showHidden();return;}
 if(e.key.toLowerCase()==='f')frameSelection();
 if(e.key.toLowerCase()==='p')$('#projection').click();
 if(e.key.toLowerCase()==='v')selectTool();if(e.key==='Home'){e.preventDefault();frameWorld();}
 if(e.key==='Delete'&&selected?.kind!=='junction')removeSelected();
 if(e.key==='Enter'&&tab==='terrain'&&active()==='groundPatch'&&terrainMode!=='box'&&draft.length>=3)finishTerrain();
 if(!e.altKey&&!e.ctrlKey&&!e.metaKey&&e.key.toLowerCase()==='r'){rotation=(rotation+Math.PI/12)%(Math.PI*2);panels();if(pointerXY)preview(pointerXY);}
});
updateLayers();view.frame(world,null);sync();savedDoc=JSON.stringify(world);
for(const [key,min,max] of [['range',0,12000],['sectionLimit',16,256],['gameRange',650,12000]]){
 const raw=localStorage.getItem('zl-view-'+key),value=Number(raw);
 if(raw!==null&&Number.isFinite(value)&&value>=min&&value<=max)view.rockport[key]=Math.round(value);
}
window.addEventListener('zl-export-target',event=>{exportTarget=event.detail;setTab('game-export');});
const showModules=initModulePanel(host);
const showPlugins=initPluginPanel(host);
const startMenu=initStartMenu({
 new:newProject,folder:()=>openProject('openGameFolder'),games:()=>host('listGames'),
 startChoices:id=>host('startWorldChoices',id),game:id=>openProject('openGame',id),project:()=>openProject('openProjectFile'),
 generate:async()=>{await host('localWindow');},
 modules:()=>{$('#start-menu').close();showModules();},
 plugins:()=>{$('#start-menu').close();showPlugins();},
 updates:()=>host('checkUpdate'),
 personalFolder:async()=>{await host('openPersonalFolder');},
 support:async()=>await host('releaseLink','support')?null:'supportPending',language:changeLanguage
});
$('#start-home').onclick=()=>startMenu.show();
function renderLanguage(){
 renderStaticText();startMenu.render();updateStats();
 for(const [id,title] of tabs){
  const button=nav.querySelector('[data-tab="'+id+'"]');
  button.title=t(title);button.querySelector('span').textContent=t(title);
 }
 for(const [id,title] of layerDefs){
  const button=layerDock.querySelector('[data-layer="'+id+'"]');
  if(button){button.ariaLabel=t(title);button.querySelector('.layer-tip').textContent=t(title);}
 }
 mapExport.title=mapExport.ariaLabel=t('ワールドマップ・レーダーマップを書き出す');
 updateLayers();
 $('#notification').hidden=true;
 view.rockport.report();panels();updateMap(true);
}
async function changeLanguage(tag){
 const previous=getLanguage();
 await setLanguage(tag);
 try{await host('localeSet',getLanguage());}
 catch(error){await setLanguage(previous);renderLanguage();throw error;}
 renderLanguage();
}
const initialization=host('localeGet').then(async ({preference,system})=>{
 if(preference)await setLanguage(preference);
 else if(languagePreference())await changeLanguage(languagePreference());
 else await setLanguage(system);
 renderLanguage();
 const conversion=await host('localProject');
 if(conversion){
  const doc=new ProjectLayers(JSON.parse(conversion.scene));games=await host('listGames');
  showConverter(conversion,games,doc.layers,host,options=>generateLocal(doc,conversion,options));return;
 }
 if(!await host('initial')||await openProject()!==true)startMenu.show();
}).catch(error=>{startMenu.show();console.error(error);});
host('listGames').then(list=>{games=list;if(['settings','buildings','props','trees','game-export'].includes(tab))panels();}).catch(()=>{});
refreshAssemblies().catch(console.error);
initialization.then(()=>host('sunsetProfiles')).then(list=>{sunsetProfiles=list;applyLighting();if(tab==='settings')panels();}).catch(()=>{});
