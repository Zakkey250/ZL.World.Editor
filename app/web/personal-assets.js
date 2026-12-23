import {LoadingManager} from 'three';
import {MTLLoader} from './vendor/addons/loaders/MTLLoader.js';
import {OBJLoader} from './vendor/addons/loaders/OBJLoader.js';
import {t} from './i18n.js';

export async function decodePersonalAsset(source,encode){
 if(source.format==='glb')return source.data;
 if(source.format!=='obj')throw Error(t('個人アセットは GLB、glTF、OBJ に対応しています。'));
 const manager=new LoadingManager();
 let started=false,failed=false;
 const finished=new Promise(resolve=>{manager.onLoad=resolve;});
 manager.onStart=()=>{started=true;};
 manager.onError=()=>{failed=true;};
 manager.setURLModifier(url=>{
  if(!/^data:image\/[a-z0-9.+-]+;base64,/i.test(url))throw Error(t('個人アセットの関連ファイルは Assets 内に置いてください。'));
  return url;
 });
 const loader=new MTLLoader(manager);
 const libraries=source.materials.map(data=>loader.parse(data,''));
 const materials={create:name=>libraries.find(library=>Object.hasOwn(library.materialsInfo,name))?.create(name)};
 const bytes=Uint8Array.from(atob(source.data),character=>character.charCodeAt(0));
 const mesh=new OBJLoader(manager).setMaterials(materials).parse(new TextDecoder('utf-8',{fatal:true}).decode(bytes));
 try{
  if(started)await finished;
  if(failed)throw Error(t('個人アセットのテクスチャを読み込めません。'));
  return await encode(mesh);
 }finally{
  const disposed=new Set();
  const dispose=resource=>{if(resource&&!disposed.has(resource)){disposed.add(resource);resource.dispose();}};
  mesh.traverse(object=>{
   dispose(object.geometry);
   for(const material of [object.material].flat())if(material){
    for(const texture of Object.values(material))if(texture?.isTexture)dispose(texture);
    dispose(material);
   }
  });
 }
}
