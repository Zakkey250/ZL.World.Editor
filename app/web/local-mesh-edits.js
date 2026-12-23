import * as T from 'three';
import {loadGameAsset,disposeGameAsset} from './rockport.js';
import {patchGeometry} from './selection.js';
import {surfaceTexturePreview} from './materials.js';
import {t} from './i18n.js';

// Resolve face IDs in the original editor batch before the city compiler
// filters layers, remaps materials or merges pages.
export async function localMeshEdits(view,host,target,placements,meshPatches=view.world.meshPatches){
 const group=new T.Group(),sources=[],geometry=[],paints=new Map(),sections=new Map();
 const removedWorldFaces=[],byId=new Map(placements.map(p=>[p.id,p]));
 const dispose=()=>{
  for(const source of sources)disposeGameAsset(source);
  for(const g of geometry)g.dispose();
  for(const paint of paints.values()){paint.map.dispose();paint.dispose();}
 };
 try{
  for(const patch of meshPatches){
   if(patch.key.startsWith('object:'))continue;
   const match=/^(?:world:([^:]+):)?(-?\d+):(\w+:\d+)$/.exec(patch.key);
   const placement=match?.[1]&&byId.get(match[1]);
   if(match?.[1]&&!placement&&view.world.worldAssemblies.some(p=>p.id===match[1]&&p.hidden))continue;
   if(!match||target!=='mw'||(match[1]?placement?.game!=='ug2':view.rockport.session?.w2c))
    throw Error(t('このゲーム形式では既設メッシュの面編集を書き出せません。変更レイヤーに保存されています。'));
   const [,id,section,batch]=match,key=section+':'+batch;
   (placement?(placement.meshEdits??=[]):removedWorldFaces).push({key,faces:patch.faces??null});
   const sectionKey=(id??'')+':'+section;
   if(!sections.has(sectionKey))sections.set(sectionKey,{stream:placement?view.linkedWorlds.get(id):view.rockport,section:+section,batches:new Map()});
   const batches=sections.get(sectionKey).batches;
   if(!batches.has(batch))batches.set(batch,[]);
   batches.get(batch).push(patch);
  }
  for(const {stream,section,batches} of sections.values()){
   const replace=new Map([...batches].filter(([,patches])=>patches.some(p=>!p.remove&&!p.hidden)));
   if(!replace.size)continue;
   const source=await loadGameAsset(host,stream.session.token,section,false,'mwSection',true,(layer,hash)=>replace.has(layer+':'+hash));
   sources.push(source);stream.root.updateMatrixWorld(true);
   const parts=[];source.traverse(mesh=>{if(mesh.isMesh)parts.push(mesh);});
   for(const part of parts){
    const patches=replace.get(part.userData.batch);
    const {result,faceMap,assignments}=patchGeometry(part.geometry,patches,stream.root.matrixWorld);geometry.push(result);
    const full=patches.some(p=>p.faces==null),faces=new Set(patches.flatMap(p=>p.faces??[]));
    const index=[],materials=[part.material],slots=new Map([[null,0]]);
    let previous=-1;
    for(let i=0;i<faceMap.length;i++){
     if(!full&&!faces.has(faceMap[i]))continue;
     const texture=assignments[i],start=index.length;
     if(!slots.has(texture)){
      if(!paints.has(texture)){
       const map=await new T.TextureLoader().loadAsync(surfaceTexturePreview(view.world,texture));
       map.colorSpace=T.SRGBColorSpace;map.wrapS=map.wrapT=T.RepeatWrapping;
       if(view.world.textures?.[texture]?.native)map.flipY=false;
       paints.set(texture,new T.MeshBasicMaterial({map,side:T.DoubleSide}));
      }
      slots.set(texture,materials.length);materials.push(paints.get(texture));
     }
     const slot=slots.get(texture);
     if(previous!==slot){result.addGroup(start,0,slot);previous=slot;}
     result.groups.at(-1).count+=3;index.push(i*3,i*3+1,i*3+2);
    }
    if(index.length){
     result.setIndex(index);result.applyMatrix4(stream.root.matrixWorld);
     group.add(new T.Mesh(result,materials));
    }
   }
  }
  return {group,removedWorldFaces,dispose};
 }catch(e){dispose();throw e;}
}
