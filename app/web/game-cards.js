import {t} from './i18n.js';
export function gameTile(game,selected,onSelect){
 const button=document.createElement('button');button.type='button';button.className='game-tile';
 button.setAttribute('aria-pressed',String(selected));button.title=game.reason?t(game.reason):game.name;
 if(game.icon){const image=document.createElement('img');image.src=game.icon;image.alt='';button.append(image);}
 else{const mark=document.createElement('span');mark.className='game-monogram';mark.textContent=({world:'NW','world-united':'WU',carbon:'C',mw:'MW',undercover:'UC',ug2:'UG2',hpr:'HPR',mw2012:'MW12','world-port':'W→MW',w2c:'W2C'})[game.id]??game.name.slice(0,3);button.append(mark);}
 const label=document.createElement('strong');label.textContent=game.name;button.append(label);
 button.onclick=onSelect;
 button.onpointermove=event=>{const rect=button.getBoundingClientRect();button.style.setProperty('--spot-x',(event.clientX-rect.left)+'px');button.style.setProperty('--spot-y',(event.clientY-rect.top)+'px');};
 return button;
}
export async function chooseSanJuan(){
 const dialog=document.createElement('dialog');dialog.className='world-start';
 const title=document.createElement('h2');title.textContent=t('World United のサンフアン島');
 const actions=document.createElement('div');actions.className='start-actions';
 dialog.append(title,actions);document.body.append(dialog);
 return await new Promise(resolve=>{
  let omit=null;
  for(const [label,value] of [['島を維持',false],['島と遠景を削除',true],['キャンセル',null]]){
   const button=document.createElement('button');button.type='button';button.textContent=t(label);
   button.onclick=()=>{omit=value;dialog.close();};actions.append(button);
  }
  dialog.addEventListener('close',()=>{dialog.remove();resolve(omit);},{once:true});
  dialog.addEventListener('keydown',event=>event.stopPropagation());dialog.showModal();
 });
}
export async function chooseStartWorld(game,choices){
 if(choices.length<2)return choices[0]??null;
 const dialog=document.createElement('dialog');dialog.className='world-start';
 const title=document.createElement('h2');title.textContent=t('開始するワールド');
 const hint=document.createElement('p');hint.textContent=t('導入先の基準座標を固定して開始します。World はマップポートとして配置します。');
 const tiles=document.createElement('div');tiles.className='game-tiles';
 const actions=document.createElement('div');actions.className='start-actions';
 const cancel=document.createElement('button');cancel.textContent=t('キャンセル');cancel.type='button';cancel.onclick=()=>dialog.close();actions.append(cancel);
 dialog.append(title,hint,tiles,actions);document.body.append(dialog);
 return await new Promise(resolve=>{
  let chosen=null;
  for(const choice of choices)tiles.append(gameTile({...choice,icon:choice.id==='native'?game.icon:choice.icon},choice.id==='native',()=>{chosen=choice;dialog.close();}));
  dialog.addEventListener('close',()=>{dialog.remove();resolve(chosen);},{once:true});
  dialog.addEventListener('keydown',event=>event.stopPropagation());dialog.showModal();
 });
}
