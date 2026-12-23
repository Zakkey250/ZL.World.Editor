// Project edits are replayed in authoring order. Stable entity IDs keep a skipped
// insertion or deletion from shifting the target of another layer's edit.
import {footprints} from './model.js';
const clone=structuredClone;
const object=x=>x!==null&&typeof x==='object'&&!Array.isArray(x);
const equal=(a,b)=>a===b||JSON.stringify(a)===JSON.stringify(b);
const safe=k=>typeof k==='string'&&!['__proto__','constructor','prototype'].includes(k);
const invalid=()=>{throw Error('変更レイヤーのデータが無効です。');};
const idRows=a=>a.every(x=>object(x)&&typeof x.id==='string')&&new Set(a.map(x=>x.id)).size===a.length;
function differences(a,b,path,out){
 if(a===b)return;
 if(object(a)&&object(b)){
  for(const k of new Set([...Object.keys(a),...Object.keys(b)])){
   if(!safe(k))invalid();
   if(!Object.hasOwn(b,k))out.push({op:'remove',path:[...path,k]});
   else if(!Object.hasOwn(a,k))out.push({op:'add',path:[...path,k],value:b[k]});
   else differences(a[k],b[k],[...path,k],out);
  }
 }else if(Array.isArray(a)&&Array.isArray(b)&&path.length===1){
  if(idRows(a)&&idRows(b)){
   const old=new Map(a.map(x=>[x.id,x])),next=new Map(b.map(x=>[x.id,x]));
   for(const id of old.keys())if(!next.has(id))out.push({op:'remove',path:[...path,{id}]});
   for(const row of b){
    const p=[...path,{id:row.id}];
    if(old.has(row.id))differences(old.get(row.id),row,p,out);else out.push({op:'add',path:p,value:row});
   }
   const natural=[...a.filter(x=>next.has(x.id)),...b.filter(x=>!old.has(x.id))];
   if(natural.some((x,i)=>x.id!==b[i].id))out.push({op:'order',path,value:b.map(x=>x.id)});
  }else{
   let start=0,end=0;
   while(start<a.length&&start<b.length&&equal(a[start],b[start]))start++;
   while(end<a.length-start&&end<b.length-start&&equal(a[a.length-1-end],b[b.length-1-end]))end++;
   if(start+end===a.length&&a.length===b.length)return;
   const removed=a.slice(start,a.length-end),added=b.slice(start,b.length-end);
   out.push({op:'splice',path,removed,added,start,after:a[start-1]??null,before:end?a[a.length-end]:null});
  }
 }else if(!equal(a,b))out.push({op:'set',path,value:b});
}
function position(parent,key){
 if(typeof key==='string'){if(!safe(key))invalid();return object(parent)?key:undefined;}
 if(!object(key)||typeof key.id!=='string')invalid();
 if(!Array.isArray(parent))return undefined;
 const i=parent.findIndex(x=>x?.id===key.id);return i<0?undefined:i;
}
function apply(root,c){
 if(!Array.isArray(c.path)||!c.path.length||c.path.length>64||c.path[0]==='changeLayers')invalid();
 let parent=root;
 for(const k of c.path.slice(0,-1)){
  const key=position(parent,k);
  if(key===undefined||!Object.hasOwn(parent,key))return;
  parent=parent[key];
 }
 const last=c.path.at(-1),key=position(parent,last),exists=key!==undefined&&Object.hasOwn(parent,key);
 if(c.op==='add'){
  if(object(last)){if(!Array.isArray(parent)||c.value?.id!==last.id)invalid();if(!exists)parent.push(clone(c.value));}
  else if(key!==undefined)parent[key]=clone(c.value);
 }else if(c.op==='remove'){
  if(exists){if(Array.isArray(parent))parent.splice(key,1);else delete parent[key];}
 }else if(c.op==='set'){if(exists)parent[key]=clone(c.value);}
 else if(c.op==='order'){
  if(!Array.isArray(c.value))invalid();
  if(!exists)return;
  const rows=parent[key],rank=new Map(c.value.map((id,i)=>[id,i]));
  const ordered=rows.filter(x=>rank.has(x.id)).sort((a,b)=>rank.get(a.id)-rank.get(b.id));
  let i=0;parent[key]=rows.map(x=>rank.has(x.id)?ordered[i++]:x);
 }else if(c.op==='splice'){
  if(!Array.isArray(c.added)||!Array.isArray(c.removed)||!Number.isSafeInteger(c.start)||c.start<0)invalid();
  if(!exists)return;
  const rows=parent[key];if(!Array.isArray(rows))invalid();
  let i=Math.min(c.start,rows.length);
  if(c.removed.length){
   const match=n=>n>=0&&n+c.removed.length<=rows.length&&c.removed.every((x,j)=>equal(x,rows[n+j]));
   if(!match(i))i=rows.findIndex((_,n)=>match(n));
   if(i<0)return;
  }else if(c.before===null)i=rows.length;
  else if(!equal(rows[i],c.before)){
   const n=rows.findIndex(x=>equal(x,c.before)),prev=rows.findLastIndex(x=>equal(x,c.after));
   i=n>=0?n:prev>=0?prev+1:i;
  }
  rows.splice(i,c.removed.length);
  for(let j=0;j<c.added.length;j+=2048)rows.splice(i+j,0,...clone(c.added.slice(j,j+2048)));
 }else invalid();
}
export function eligible(layer,available){return layer.games.every(game=>available.has(game));}
// A later layer may place an object from an optional model or attach a road to
// an optional node. Keep these references in the journal for a full installation.
function resolveReferences(w,base){
 const original=new Map((base.roads??[]).map(r=>[r.id,r]));
 w.roads=w.roads.filter(r=>{
  for(const end of ['a','b'])if(!Object.hasOwn(w.nodes,r[end])){
   const old=original.get(r.id)?.[end];
   if(old===undefined||!Object.hasOwn(w.nodes,old))return false;
   r[end]=old;
  }
  return true;
 });
 w.objects=w.objects.filter(o=>Object.hasOwn(footprints,o.type)||Object.hasOwn(w.models,o.type));
 const index=rows=>new Set((rows??[]).map(r=>r.id));
 const roads=index(w.roads),objects=index(w.objects),cities=index(w.worldAssemblies),ground=index(w.groundPatches);
 const mesh=key=>{
  const [type,id]=key.split(':',2);
  return type==='world'?cities.has(id):type==='object'?objects.has(id):true;
 };
 if(w.meshPatches)w.meshPatches=w.meshPatches.filter(p=>mesh(p.key));
 if(w.tunnelRoofs)w.tunnelRoofs=w.tunnelRoofs.filter(mesh);
 if(w.contactBindings)w.contactBindings=w.contactBindings.filter(p=>mesh(p.target.key));
 if(w.strokes)w.strokes=w.strokes.filter(p=>!p.patch||ground.has(p.patch));
 for(const [id,p] of Object.entries(w.nativeContacts??{}))if(p.placement&&!cities.has(p.placement))delete w.nativeContacts[id];
 for(const [id,j] of Object.entries(w.junctions??{})){
  if(!Object.hasOwn(w.nodes,id))delete w.junctions[id];
  else for(const arm of Object.keys(j.arms??{}))if(!roads.has(arm))delete j.arms[arm];
 }
 const sets={road:roads,object:objects,worldAssembly:cities,groundPatch:ground};
 for(const g of w.groups??[])g.items=g.items.filter(r=>r.kind==='meshPart'?mesh(r.key):!sets[r.kind]||sets[r.kind].has(r.id));
}
export class ProjectLayers{
 constructor(doc){
  const {changeLayers:stored,...base}=doc;
  this.base=clone(base);
  if(stored&&(stored.version!==1||!Array.isArray(stored.layers)||!Array.isArray(stored.edits)))invalid();
  this.layers=clone(stored?.layers??[]);this.edits=clone(stored?.edits??[]);
  const ids=new Set();
  for(const l of this.layers){
   if(!l||typeof l.id!=='string'||!l.id||ids.has(l.id)||typeof l.name!=='string'||!Array.isArray(l.games)||l.games.some(g=>typeof g!=='string'))invalid();ids.add(l.id);
  }
  if(this.edits.some(e=>!e||e.layer!==null&&!ids.has(e.layer)||!Array.isArray(e.changes)))invalid();
  this.active=null;
 }
 materialize(available,except=null,pending=[]){
  const w=clone(this.base),ids=new Set(this.layers.filter(l=>l.id!==except&&eligible(l,available)).map(l=>l.id));
  for(const e of this.edits)if(e.layer===null||ids.has(e.layer))for(const c of e.changes)apply(w,c);
  if(this.active===null||ids.has(this.active))for(const c of pending)apply(w,c);
  if(ids.size!==this.layers.length)resolveReferences(w,this.base);
  return w;
 }
 affected(w,available,id){
  if(!this.layers.some(l=>l.id===id&&eligible(l,available)))return [];
  const pending=[];
  if(this.snapshot)differences(this.snapshot,w,[],pending);
  const before=this.materialize(available,id,pending),changes=[];
  differences(before,w,[],changes);
  const result=new Map();
  const put=(kind,item,key)=>{
   if(item===undefined)return;
   result.set(JSON.stringify([kind,key??item]),{kind,item,key,before});
  };
  const record=c=>{
   const [kind,k]=c.path;
   if(c.op==='order'){
    for(const key of c.value)put(kind,w[kind].find(r=>r.id===key),key);
   }else if(c.op==='splice'){
    const removed=new Set(c.removed.map(v=>JSON.stringify(v))),added=new Set(c.added.map(v=>JSON.stringify(v)));
    for(const item of c.removed)if(!added.has(JSON.stringify(item)))put(kind,item);
    for(const item of c.added)if(!removed.has(JSON.stringify(item)))put(kind,item);
   }else if(k!==undefined){
    const key=object(k)?k.id:k;
    const row=v=>object(k)?v?.find(r=>r.id===key):v?.[key];
    put(kind,row(w[kind])??row(before[kind])??row(this.base[kind]),key);
   }else put(kind,w[kind]);
  };
  changes.forEach(record);
  // Later edits can override a value on the same object without changing
  // which object this layer targets.
  for(const e of this.edits)if(e.layer===id)e.changes.forEach(record);
  if(this.active===id)pending.forEach(record);
  return [...result.values()];
 }
 checkpoint(w){this.snapshot=clone(w);}
 flush(w){
  if(!this.snapshot)return;
  const changes=[];differences(this.snapshot,w,[],changes);
  if(changes.length){this.edits.push({layer:this.active,changes:clone(changes)});this.checkpoint(w);}
 }
 document(w){
  this.flush(w);
  return {...this.base,changeLayers:{version:1,layers:this.layers,edits:this.edits}};
 }
}
