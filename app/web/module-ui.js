import {t} from './i18n.js';

export function initModulePanel(host) {
 const specify=source=>[source.targetGame?[source.sourceGame==='any'?t('全ゲーム'):source.sourceGame,source.targetGame].join(' → '):source.sourceGame,source.format,
  ...(source.requirements??[]).map(reference=>t(reference.required?'必須の追加参照元':'任意の追加参照元')+': '+reference.name+' ('+reference.purpose+')'+
   (reference.sourceVariants?.length?' ['+reference.sourceVariants.join(' / ')+']':''))].join(' · ');
 return initExtensionPanel(host,'modules','モジュールを読み込み中…','モジュールを配置して、再読み込みしてください。',[
  {kind:'unpacker',list:'unpackers',empty:'抽出器がありません（.unp）',specify,
   prompt:()=>t('原本フォルダーと保存先を選択してください。'),done:'抽出完了\n{0}'},
  {kind:'converter',list:'converters',empty:'変換器がありません（.cnv）',specify,
   prompt:item=>t(item.requiresTarget?'抽出結果、移植先ゲーム、保存先のフォルダーを選択してください。':'抽出結果のフォルダーと保存先を選択してください。'),done:'変換完了\n{0}'}
 ]);
}

export function initPluginPanel(host) {
 return initExtensionPanel(host,'plugins','プラグインを読み込み中…','プラグインを配置して、再読み込みしてください。',[
  {kind:'plugin',list:'plugins',empty:'プラグインがありません（.zlplugin）',
   specify:item=>item.requiresProject?t('保存済みのプロジェクトを使用します。'):'',
   prompt:item=>t(item.requiresProject?'保存済みのプロジェクトと保存先を選択してください。':'実行結果の保存先を選択してください。'),done:'プラグイン実行完了\n{0}'}
 ]);
}

function initExtensionPanel(host,prefix,loading,empty,definitions) {
 const byId=id=>document.getElementById(id);
 const dialog=byId(prefix+'-dialog'), controls=byId(prefix+'-controls');
 const root=byId(prefix+'-root'), status=byId(prefix+'-status'), issues=byId(prefix+'-issues');
 const cancel=byId(prefix+'-cancel'), close=byId(prefix+'-close'), folder=byId(prefix+'-folder');
 const groups=definitions.map(definition=>({...definition,
  select:byId('module-'+definition.kind),run:byId('module-run-'+definition.kind),
  info:byId('module-'+definition.kind+'-info'),entries:[]
 }));
 let operation=null;

 function message(value='',error=false) {
  status.textContent=value;
  status.hidden=!value;
  status.toggleAttribute('data-error',error);
 }

 function current(group){return group.entries.find(entry=>entry.id===group.select.value);}

 function selectModule(group) {
  const item=current(group), detail=item?group.specify(item):'';
  group.run.disabled=!item;
  group.info.hidden=!detail;
  group.info.textContent=detail;
 }

 function setEntries(group,entries) {
  const previous=group.select.value;
  group.entries=entries;
  group.select.replaceChildren(...entries.map(item=>new Option(item.name,item.id)));
  if(entries.some(item=>item.id===previous))group.select.value=previous;
  if(!entries.length)group.select.add(new Option(t(group.empty),''));
  group.select.disabled=!entries.length;
  selectModule(group);
 }

 async function perform(name,task) {
  if(operation)return;
  operation={name};
  controls.disabled=true;
  close.disabled=true;
  cancel.hidden=name!=='run';
  cancel.disabled=false;
  dialog.setAttribute('aria-busy','true');
  try {
   await task();
  } catch(error) {
   message(t(error.message),true);
  } finally {
   operation=null;
   controls.disabled=false;
   close.disabled=false;
   cancel.hidden=true;
   dialog.removeAttribute('aria-busy');
  }
 }

 function reload() {
  return perform('reload',async()=>{
   message(t(loading));
   const list=await host(prefix+'List');
   root.textContent=list.root;
   root.hidden=false;
   for(const group of groups)setEntries(group,list[group.list]);
   issues.querySelector('ul').replaceChildren(...list.issues.map(issue=>{
    const line=document.createElement('li');
    line.textContent=issue.file+' · '+t(issue.message);
    return line;
   }));
   issues.hidden=!list.issues.length;
   if(issues.hidden)issues.open=false;
   message(groups.some(group=>group.entries.length)?'':t(empty));
  });
 }

 for(const group of groups) {
  group.select.onchange=()=>selectModule(group);
  group.run.onclick=()=>perform('run',async()=>{
   const item=current(group);
   if(!item)return;
   if(item.projectExport&&item.id!=='nfs-hpr-to-mw'){dialog.close();window.dispatchEvent(new CustomEvent('zl-export-target',{detail:item.targetGame}));return;}
   message(group.prompt(item));
   const arg=prefix==='plugins'?{id:item.id}:{kind:group.kind,id:item.id};
   const result=await host(prefix+'Run',arg);
   message(result?t(group.done,result.path):t('操作を中止しました。'));
  });
 }
 byId(prefix+'-reload').onclick=reload;
 folder.onclick=()=>perform('folder',async()=>{await host(prefix+'OpenFolder');message();});
 cancel.onclick=async()=>{
  const running=operation;
  if(running?.name!=='run')return;
  cancel.disabled=true;
  try {
   const stopped=await host(prefix+'Cancel');
   if(operation===running)message(t(stopped?'実行を中止しています…':'ファイル選択を閉じると中止できます。'));
  } catch(error) {
   if(operation===running)message(t(error.message),true);
  } finally {
   if(operation===running)cancel.disabled=false;
  }
 };
 close.onclick=()=>dialog.close();
 dialog.addEventListener('cancel',event=>{if(operation)event.preventDefault();});
 dialog.addEventListener('keydown',event=>event.stopPropagation());
 return ()=>{
  if(dialog.open)return;
  dialog.showModal();
  void reload().then(()=>{
   if(dialog.open)(groups.find(group=>!group.select.disabled)?.select??folder).focus();
  });
 };
}
