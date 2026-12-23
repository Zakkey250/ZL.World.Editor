import {decodePage} from './page.js';

export class PageDecoder {
 constructor(){
  this.workers=[];
  this.limit=Math.min(4,Math.max(1,Math.floor((navigator.hardwareConcurrency??4)/4)));
 }
 async decode(buffer){
  const inline=()=>decodePage(new Uint8Array(buffer),{installed:true});
  if(this.disabled)return inline();
  let slot=this.workers.find(worker=>!worker.busy);
  try{
   if(!slot&&this.workers.length<this.limit){
    slot={worker:new Worker(new URL('./page-worker.js',import.meta.url),{type:'module'}),busy:false};
    this.workers.push(slot);
   }
  }catch{this.disabled=true;return inline();}
  if(!slot)return inline();
  const fallback=buffer.slice(0);
  try{
   slot.busy=true;
   return await new Promise((resolve,reject)=>{
    slot.cancel=()=>reject(Error('section decode cancelled'));
    slot.worker.onmessage=({data})=>data.error?reject(Error(data.error)):resolve(data.scene);
    slot.worker.onerror=event=>{event.preventDefault();reject(Error('worker startup'));};
    slot.worker.postMessage(buffer,[buffer]);
   });
  }catch(error){
   if(error.message!=='worker startup')throw error;
   slot.worker.terminate();this.workers=this.workers.filter(s=>s!==slot);this.disabled=true;
   return decodePage(new Uint8Array(fallback),{installed:true});
  }finally{slot.busy=false;slot.cancel=null;}
 }
 dispose(){
  for(const slot of this.workers){slot.cancel?.();slot.worker.terminate();}
  this.workers=[];
 }
}
