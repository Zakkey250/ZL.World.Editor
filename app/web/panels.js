import {numberText,t} from './i18n.js';

const clamp=(n,min,max)=>Math.max(min,Math.min(max,n));
function stored(key,fallback){
 try{return JSON.parse(localStorage.getItem(key))??fallback;}
 catch{return fallback;}
}
let rows=clamp(Number(stored('zl-asset-rows',3))||3,1,10);
let columns=clamp(Number(stored('zl-asset-columns',Math.floor((stored('zl-asset-width',510)-20)/94)))||5,2,20);
let position=stored('zl-inspector-position',null);
function drag(handle,move,done){
 handle.onpointerdown=e=>{
  if(e.button!==0)return;
  e.preventDefault();handle.setPointerCapture(e.pointerId);
  const x=e.clientX,y=e.clientY;
  handle.onpointermove=b=>move(b.clientX-x,b.clientY-y);
  handle.onpointerup=handle.onpointercancel=()=>{
   handle.onpointermove=null;done?.();
  };
 };
}
function inspectorPosition(panel,pivot){
 const width=panel.offsetWidth||210,height=panel.offsetHeight||250,limitX=Math.max(12,innerWidth-width-12);
 if(position&&Number.isFinite(position.x)&&Number.isFinite(position.y)){
  return [clamp(position.x*innerWidth,12,limitX),clamp(position.y*innerHeight,76,Math.max(76,innerHeight-height-87))];
 }
 const side=pivot&&pivot[0]>innerWidth*.51?74:innerWidth-width-64;
 return [clamp(side,12,limitX),clamp((pivot?.[1]??220)-height*.36,82,Math.max(82,innerHeight-height-87))];
}
export function placeInspector(panel,pivot){
 if(!panel)return;
 const [x,y]=inspectorPosition(panel,pivot);
 panel.style.left=x+'px';panel.style.top=y+'px';
}
export function wireInspector(panel,getPivot){
 panel.classList.add('floating-inspector');
 const handle=document.createElement('button');
 handle.className='panel-grip';handle.type='button';handle.textContent='⠿';
 handle.title=t('ドラッグでカードを移動・ダブルクリックで自動配置');handle.ariaLabel=t('選択カードを移動');
 panel.prepend(handle);let start=null;
 drag(handle,(dx,dy)=>{
  start??=[panel.offsetLeft,panel.offsetTop];
  position={x:(start[0]+dx)/innerWidth,y:(start[1]+dy)/innerHeight};
  placeInspector(panel,getPivot());
 },()=>{start=null;if(position)localStorage.setItem('zl-inspector-position',JSON.stringify(position));});
 handle.ondblclick=()=>{position=null;localStorage.removeItem('zl-inspector-position');placeInspector(panel,getPivot());};
 queueMicrotask(()=>placeInspector(panel,getPivot()));
}
export function wireAssetDrawer(panel){
 const handle=document.createElement('button');handle.type='button';handle.className='drawer-grip';
 handle.title=t('横にドラッグして列数、縦にドラッグして行数を変更');handle.ariaLabel=t('アセット一覧を伸縮');
 const controls=document.createElement('div');controls.className='drawer-sizing';
 const label=document.createElement('output');label.ariaLive='polite';
 const metrics=()=>({columns:Math.min(columns,Math.max(2,Math.floor((innerWidth-342)/94))),
  rows:Math.min(rows,Math.max(1,Math.floor((innerHeight-335)/98)))});
 const save=()=>{localStorage.setItem('zl-asset-rows',String(rows));localStorage.setItem('zl-asset-columns',String(columns));};
 const apply=()=>{
  const visible=metrics();
  panel.style.setProperty('--asset-rows',visible.rows);
  panel.style.setProperty('--asset-columns',visible.columns);
  panel.style.setProperty('--asset-width',(visible.columns*94+20)+'px');
  label.textContent=t('{0} 列 × {1} 行',numberText(visible.columns),numberText(visible.rows));
 };
 const resize=(dx,dy)=>{
  columns=clamp(metrics().columns+dx,2,20);rows=clamp(metrics().rows+dy,1,10);apply();save();
 };
 for(const [symbol,title,dx,dy] of [['−','列を減らす',-1,0],['＋','列を増やす',1,0],['−','行を減らす',0,-1],['＋','行を増やす',0,1]]){
  const button=document.createElement('button');button.type='button';button.textContent=symbol;
  button.title=t(title);button.ariaLabel=t(title);button.onclick=()=>resize(dx,dy);controls.append(button);
 }
 controls.prepend(label);panel.classList.add('asset-drawer');panel.prepend(handle,controls);apply();let start=null;
 drag(handle,(dx,dy)=>{
  start??=metrics();
  columns=clamp(start.columns+Math.round(dx/47),2,20);rows=clamp(start.rows-Math.round(dy/72),1,10);apply();
 },()=>{start=null;save();});
 handle.onkeydown=e=>{
  if(!['ArrowUp','ArrowDown','ArrowLeft','ArrowRight'].includes(e.key))return;
  e.preventDefault();
  if(e.key==='ArrowUp'||e.key==='ArrowDown')resize(0,e.key==='ArrowUp'?1:-1);
  else resize(e.key==='ArrowRight'?1:-1,0);
 };
}
