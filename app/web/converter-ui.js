import {eligible} from './project-layers.js';
import {t} from './i18n.js';

function element(tag,text,cls){
 const n=document.createElement(tag);if(text)n.textContent=t(text);if(cls)n.className=cls;return n;
}
function control(caption,field){const l=element('label',caption);l.append(field);return l;}
function button(label,fn){const b=element('button',label);b.type='button';b.onclick=fn;return b;}
function option(value,label){return new Option(label,value);}
export function layerOptions(layer,games,canWrap){
 const d=element('dialog',null,'project-options'),form=element('form');
 const name=element('input');name.value=layer?.name??'';name.required=true;name.maxLength=120;
 const needed=new Set(layer?.games??[]);
 form.append(element('h2','変更レイヤーの設定'),control('名前',name),element('p','適用に必要なゲーム（すべて所持）'));
 const grid=element('div',null,'project-checks');
 for(const g of games){
  const check=element('input');check.type='checkbox';check.checked=needed.has(g.id);
  check.onchange=()=>check.checked?needed.add(g.id):needed.delete(g.id);
  grid.append(control(g.name,check));
 }
 form.append(grid);
 const wrap=element('input');wrap.type='checkbox';
 if(canWrap)form.append(control('現在の編集内容をこのレイヤーに移す',wrap));
 const ok=element('button','保存');ok.type='submit';
 form.append(button('キャンセル',()=>d.close()),ok);d.append(form);document.body.append(d);
 return new Promise(resolve=>{
  let result=null;form.onsubmit=e=>{e.preventDefault();if(!name.value.trim()){name.focus();return;}result={name:name.value.trim(),games:[...needed],wrap:wrap.checked};d.close();};
  d.onclose=()=>{d.remove();resolve(result);};d.showModal();name.focus();
 });
}

export function showConverter(info,library,layers,host,generate){
 const d=element('dialog',null,'project-options local-converter'),form=element('form'),body=element('fieldset'),status=element('p');
 const target=element('select'),name=element('input'),parent=element('output'),preview=element('ul'),run=element('button','生成する');
 const selected=new Set(library.filter(g=>g.path).map(g=>g.id)),files=new Map(library.map(g=>[g.id,g.path])),mods=new Map();
 const rows=new Map();let output='',working=false;
 form.append(element('h2','プロジェクトから新しいゲームを生成する'),element('p',info.name),body,status);
 for(const g of library.filter(g=>g.canExport))target.add(option(g.id,g.name));
 if([...target.options].some(o=>o.value===info.game))target.value=info.game;
 name.value=info.name+' - '+target.value.toUpperCase();name.required=true;
 body.append(control('ベースゲーム',target),element('h3','利用するゲームとテクスチャMOD'));
 function refresh(){
  selected.add(target.value);
  for(const [id,row] of rows){
   row.check.checked=selected.has(id);row.check.disabled=id===target.value||!files.get(id);
   row.path.textContent=files.get(id)??t('未設定');row.tex.textContent=mods.get(id)??'';
  }
  const available=new Set([...selected].filter(id=>files.get(id)));
  preview.replaceChildren();
  for(const layer of layers){
   const missing=layer.games.filter(g=>!available.has(g)).map(id=>library.find(g=>g.id===id)?.name??id);
   preview.append(element('li',layer.name+' · '+(eligible(layer,available)?t('適用'):t('除外')+' ('+missing.join(', ')+')')));
  }
  run.disabled=!output||!files.get(target.value)||!name.value.trim();
 }
 async function pick(fn){try{await fn();refresh();}catch(e){status.textContent=e.message;}}
 for(const g of library){
  const row=element('div',null,'local-source'),check=element('input'),path=element('small'),tex=element('small');check.type='checkbox';
  check.onchange=()=>{if(check.checked)selected.add(g.id);else selected.delete(g.id);refresh();};
  row.append(control(g.name,check),button('ゲームを選択',()=>pick(async()=>{
   const p=await host('localGame',g.id);if(p){files.set(g.id,p);selected.add(g.id);}
  })),button('テクスチャMOD…',()=>pick(async()=>{const p=await host('localTextures');if(p)mods.set(g.id,p);})),
  button('MODを外す',()=>{mods.delete(g.id);refresh();}),path,tex);rows.set(g.id,{check,path,tex});body.append(row);
 }
 target.onchange=refresh;name.oninput=refresh;
 if(layers.length)body.append(element('h3','レイヤーの適用結果'),preview);
 body.append(control('新しいフォルダー名',name),button('出力先を選択…',()=>pick(async()=>{const p=await host('localParent');if(p){output=p;parent.value=p;}})),parent);
 run.type='submit';body.append(run);
 body.append(button('閉じる',()=>host('localClose').catch(err=>{status.textContent=err.message;})));
 d.addEventListener('cancel',e=>{e.preventDefault();if(!working)host('localClose').catch(err=>{status.textContent=err.message;});});
 d.addEventListener('keydown',e=>e.stopPropagation());
 form.onsubmit=async e=>{
  e.preventDefault();if(working||run.disabled)return;working=true;body.disabled=true;
  status.textContent=t('ゲームをコピーして変換しています…');
  try{
   const inputs=Object.fromEntries([...files].filter(([id,p])=>selected.has(id)&&p));
   const overrides=Object.fromEntries([...mods].filter(([id])=>Object.hasOwn(inputs,id)));
   const result=await generate({target:target.value,name:name.value.trim(),parent:output,files:inputs,mods:overrides});
   status.textContent=t('生成完了')+' · '+result;
  }catch(err){status.textContent=err.message;}
  finally{body.disabled=false;working=false;refresh();}
 };
 d.append(form);document.body.append(d);refresh();d.showModal();
}
