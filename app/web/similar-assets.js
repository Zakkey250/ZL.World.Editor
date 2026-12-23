import * as T from 'three';
import {copyFaceGeometry} from './mesh-copy.js';
import {thumbnail} from './view.js';
import {similarAssetNames} from './model-selection.js';
import {objectClassificationName} from './object-types.js';
import {catalog} from './model.js';
import {t} from './i18n.js';

export function similarAssetCandidates(view,world,name){
 const known=new Map();
 for(const source of [view.rockport,...view.linkedWorlds.values()])for(const entry of source.meshes.values())for(const run of entry.modelRuns??[])
  if(!known.has(run.Name))known.set(run.Name,{name:run.Name,source,instance:run.Instance});
 for(const [type,model] of Object.entries(world.models))if(view.custom.has(type)){
  const name=objectClassificationName(type,world.models,catalog);if(!known.has(name))known.set(name,{name,type});
 }
 return similarAssetNames(name,[...known.keys()]).map(name=>known.get(name));
}
function candidateThumbnail(view,candidate){
 if(candidate.type)return thumbnail(candidate.type,view.custom.get(candidate.type));
 const group=new T.Group();
 for(const entry of candidate.source.meshes.values()){
  const ranges=entry.modelRuns?.filter(run=>run.Instance===candidate.instance&&run.Name===candidate.name);
  if(!ranges?.length)continue;
  const faces=ranges.flatMap(run=>Array.from({length:run.Faces},(_,i)=>run.FirstFace+i));
  group.add(...copyFaceGeometry(entry,faces));
 }
 if(!group.children.length)return null;
 group.userData.bounds=new T.Box3().setFromObject(group);
 try{return thumbnail('similar:'+candidate.source.session?.token+':'+candidate.name+':'+candidate.instance,group);}
 finally{for(const mesh of group.children)mesh.geometry.dispose();}
}
export function confirmSimilarAssets(view,world,name,layerLabel){
 const candidates=similarAssetCandidates(view,world,name);if(!candidates.length)return Promise.resolve([]);
 const dialog=document.createElement('dialog');dialog.className='similar-assets';
 const heading=document.createElement('h2');heading.textContent=t('類似アセットにも適用しますか？');
 const description=document.createElement('p');description.textContent=name+' → '+layerLabel;
 const info=document.createElement('p');info.className='info';info.textContent=t('読み込み済みのモデルから同じ名前系列の候補を検出しました。サムネイルを確認し、適用する候補にチェックしてください。');
 const list=document.createElement('div');list.className='similar-asset-grid';
 const checks=[];
 for(const candidate of candidates){
  const card=document.createElement('label');card.className='similar-asset-card';
  const check=document.createElement('input');check.type='checkbox';check.value=candidate.name;checks.push(check);
  const image=document.createElement('img');image.alt=candidate.name;
  try{const url=candidateThumbnail(view,candidate);if(url)image.src=url;}catch{image.alt=t('プレビューを作成できません');}
  const title=document.createElement('span');title.textContent=candidate.name;
  card.append(check,image,title);list.append(card);
 }
 const actions=document.createElement('div');actions.className='similar-asset-actions';
 dialog.append(heading,description,info,list,actions);document.body.append(dialog);
 return new Promise(resolve=>{
  let done=false;const finish=value=>{if(done)return;done=true;dialog.close();dialog.remove();resolve(value);};
  const add=(label,hint,action)=>{const button=document.createElement('button');button.type='button';button.textContent=t(label);button.title=t(hint);button.onclick=action;actions.append(button);};
  add('すべてチェック','表示中の候補をすべてチェックします。適用するまでは分類を変更しません。',()=>{for(const check of checks)check.checked=true;});
  add('チェックしたものに適用','選択中のモデルと、チェックした候補の分類を変更します。',()=>finish(checks.filter(check=>check.checked).map(check=>check.value)));
  add('候補を保留する','選択中のモデルだけ分類を変更します。候補の分類は変更せず、次回も候補として表示します。',()=>finish([]));
  add('キャンセル','選択中のモデルも候補も分類を変更せずに閉じます。',()=>finish(null));
  dialog.oncancel=event=>{event.preventDefault();finish(null);};dialog.showModal();
 });
}
