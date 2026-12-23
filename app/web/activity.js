import {t} from './i18n.js';

const pending=new Map();let next=0,timer=null,indicator;
function render(){
 if(!pending.size){if(indicator)indicator.hidden=true;return;}
 if(!indicator){
  indicator=document.createElement('div');indicator.className='dashring';indicator.setAttribute('role','status');indicator.setAttribute('aria-live','polite');
  indicator.innerHTML='<svg viewBox="0 0 40 40" aria-hidden="true"><circle cx="20" cy="20" r="16"/></svg><span></span>';
  document.body.append(indicator);
 }
 const surface=[...document.querySelectorAll('dialog[open]')].at(-1)??document.body;if(indicator.parentNode!==surface)surface.append(indicator);
 indicator.querySelector('span').textContent=t([...pending.values()].at(-1));indicator.hidden=false;
}
export function beginActivity(label='処理中…'){
 const id=++next;pending.set(id,label);
 if(timer===null)timer=setTimeout(()=>{timer=null;render();},180);
 let closed=false;
 return ()=>{if(closed)return;closed=true;pending.delete(id);if(!pending.size){clearTimeout(timer);timer=null;}if(timer===null)render();};
}
export async function withActivity(fn,label='処理中…'){
 const end=beginActivity(label);
 try{await new Promise(resolve=>requestAnimationFrame(()=>setTimeout(resolve,0)));return await fn();}
 finally{end();}
}
