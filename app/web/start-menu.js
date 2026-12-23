import {chooseStartWorld} from './game-cards.js';
import {getLanguage,languages,t} from './i18n.js';

const copy={new:'新規作成',folder:'ゲームフォルダから開く',games:'設定済みゲームから開く',project:'プロジェクトから開く',
  generate:'プロジェクトから新しいゲームを生成する',modules:'抽出・変換モジュール',plugins:'プラグイン',updates:'アップデートチェック',support:'開発支援',personalFolder:'個人設定フォルダを開く',language:'言語設定',close:'閉じる',home:'スタートメニュー',
  empty:'設定済みのゲームがありません。ゲームフォルダから開くか、設定で登録してください。',
  progress:'読み込み中…',supportPending:'開発支援ページは準備中です。'
};

export function initStartMenu(actions){
 const menu=document.getElementById('start-menu'),locale=document.getElementById('start-language');
 const home=document.getElementById('home-menu'),close=document.getElementById('start-close');
 const games=document.getElementById('start-games'),status=document.getElementById('start-status');
 const gameButton=menu.querySelector('[data-start="games"]');
 let busy=false;
 locale.replaceChildren(...languages.map(([code,label])=>new Option(label,code)));
 function render(){
  locale.value=getLanguage();
  for(const item of menu.querySelectorAll('[data-start]'))item.querySelector('span').textContent=t(copy[item.dataset.start]);
  menu.querySelector('[data-text="language"]').textContent=t(copy.language);
  close.setAttribute('aria-label',t(copy.close));
  home.title=t(copy.home);home.setAttribute('aria-label',home.title);
  games.setAttribute('aria-label',t(copy.games));
 }
 function message(value=''){status.textContent=value;status.hidden=!value;}
 function hideGames(){games.hidden=true;gameButton.setAttribute('aria-expanded','false');}
 async function run(callback,progress=true){
  if(busy)return;
  busy=true;locale.disabled=true;menu.setAttribute('aria-busy','true');message(progress?t(copy.progress):'');
  try{
   const result=await callback();
   message(typeof result==='string'?t(copy[result]??result):'');
   if(result===true)menu.close();
  }catch(error){message(error.message);}
  finally{busy=false;locale.disabled=false;menu.removeAttribute('aria-busy');}
 }
 async function listGames(){
  if(!games.hidden){hideGames();return;}
  const list=(await actions.games()).filter(game=>game.path);
  games.replaceChildren();
  if(!list.length){const empty=document.createElement('p');empty.textContent=t(copy.empty);games.append(empty);}
  for(const game of list){
   const button=document.createElement('button');
   button.type='button';button.textContent=game.name;button.title=game.path;
   button.onclick=()=>run(async()=>{const choice=await chooseStartWorld(game,await actions.startChoices(game.id));return choice?actions.game({id:game.id,startWorld:choice}):null;});
   games.append(button);
  }
  games.hidden=false;gameButton.setAttribute('aria-expanded','true');
  games.querySelector('button')?.focus();
 }
 for(const item of menu.querySelectorAll('[data-start]')){
  const key=item.dataset.start;
  item.onclick=()=>run(key==='games'?listGames:actions[key],key!=='support');
  item.addEventListener('pointermove',event=>{
   const rect=item.getBoundingClientRect();
   item.style.setProperty('--rx',((.5-(event.clientY-rect.top)/rect.height)*9)+'deg');
   item.style.setProperty('--ry',(((event.clientX-rect.left)/rect.width-.5)*12)+'deg');
  });
  item.addEventListener('pointerleave',()=>{item.style.removeProperty('--rx');item.style.removeProperty('--ry');});
 }
 locale.onchange=()=>run(async()=>{try{await actions.language(locale.value);hideGames();}finally{render();}},false);
 close.onclick=()=>{if(!busy)menu.close();};
 menu.addEventListener('cancel',event=>{if(busy)event.preventDefault();});
 menu.addEventListener('keydown',event=>event.stopPropagation());
 function show(){if(!menu.open){hideGames();message();menu.showModal();}}
 home.onclick=show;
 render();
 return {show,render};
}
