export const languages=Object.freeze([['ja','日本語'],['en','English']]);
const key='zl-language';
export const languagePreference=()=>localStorage.getItem(key)??localStorage.getItem('zl-start-language');
let language='ja',catalogPromise,lookup=new Map();
let fragments=[],templates=[];
export const getLanguage=()=>language;
const japanese=/[ぁ-んァ-ヶ一-龯]/u;
const slot=/\{(\d+)\}/g;

export async function setLanguage(tag){
 if(!languages.some(([id])=>id===tag))tag='ja';
 if(tag==='en'){
  catalogPromise??=fetch(new URL('locales/en.json',import.meta.url)).then(response=>{
   if(!response.ok)throw Error('The English language catalog could not be loaded.');
   return response.json();
  }).catch(error=>{catalogPromise=null;throw error;});
  lookup=new Map(Object.entries(await catalogPromise));
  fragments=[...lookup].filter(([source])=>source.length>1&&!source.includes('{')&&
   japanese.test(source)).sort(([a],[b])=>b.length-a.length);
  templates=[...lookup].filter(([source])=>/\{\d+\}/.test(source)).map(([source,target])=>{
   const pieces=source.split(/\{(\d+)\}/);
   const regex=pieces.map((part,i)=>i%2?'(.+?)':RegExp.escape(part)).join('');
   return {pattern:new RegExp('^'+regex+'$','su'),indices:pieces.filter((_,i)=>i%2===1),target};
  });
 }
 language=tag;
 localStorage.setItem(key,tag);
 document.documentElement.lang=tag;
}

export function t(source,...values){
 if(typeof source!=='string')return source;
 const message=language==='en'?(lookup.get(source)??source):source;
 if(values.length)return message.replace(slot,(match,index)=>values[Number(index)]??match);
 return message;
}

// Use on generated status text that combines existing labels with names or measurements.
export function statusText(source){
 const exact=t(source);
 if(language!=='en'||exact!==source||typeof source!=='string'||!japanese.test(source))return exact;
 for(const {pattern,indices,target} of templates){
  const match=source.match(pattern);
  if(match)return target.replace(slot,(placeholder,index)=>{
   const capture=indices.indexOf(index);
   return capture<0?placeholder:t(match[capture+1]);
  });
 }
 let text='',at=0;
 while(at<source.length){
  const matched=fragments.find(([part])=>source.startsWith(part,at));
  if(matched){text+=matched[1];at+=matched[0].length;}
  else text+=source[at++];
 }
 return text;
}

export function numberText(value){
 return new Intl.NumberFormat(language).format(value);
}

export function initStaticText(root=document.body){
 const labels=[];
 const walker=document.createTreeWalker(root,NodeFilter.SHOW_TEXT);
 for(let node;node=walker.nextNode();){
  if(!japanese.test(node.data)||node.parentElement.closest('script,style,select option'))continue;
  const original=node.data;
  labels.push(()=>{node.data=original.replace(original.trim(),t(original.trim()));});
 }
 for(const node of root.querySelectorAll('[title],[aria-label],[placeholder]')){
  for(const attr of ['title','aria-label','placeholder']){
   const original=node.getAttribute(attr);
   if(original&&japanese.test(original))labels.push(()=>node.setAttribute(attr,t(original)));
  }
 }
 return ()=>{for(const render of labels)render();};
}
