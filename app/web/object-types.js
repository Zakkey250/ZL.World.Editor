export const objectTypeLayers=new Set(['terrain','roads','buildings','props','plants','signs','water','barrierWalls','backdrop','tunnelRoof']);
export function modelRunLayer(run,fallback){
 const layer=run?.AutomaticLayer;
 return !layer?fallback:layer==='RaceBarriers'?'race':layer[0].toLowerCase()+layer.slice(1);
}
export function classificationLayerForRun(rules,game,run,fallback){
 if((game==='world'||game==='world-united')&&run?.Movable&&run.AutomaticLayer==='Props')return 'props';
 return classificationFor(rules,game,run?.Name)??modelRunLayer(run,fallback);
}
export function mergeClassifications(project=[],baseline=[]){
 const key=rule=>(rule.Game??rule.game)+':'+(rule.Name??rule.name).toUpperCase();
 return [...new Map([...baseline,...project].map(rule=>[key(rule),structuredClone(rule)])).values()];
}
export function objectClassificationName(type,models,catalog){
 return models[type]?.name??catalog.buildings.find(([id])=>id===type)?.[1]??type;
}
export function classificationFor(rules,game,name){
 const rule=classificationRule(rules,game,name);return rule?.Layer??rule?.layer??null;
}
export const classificationBaseName=name=>name.toUpperCase().replace(/(?:_DEINST\d+_[A-Z]\d+|_LOD\d+)+$/,'');
const ruleIndexes=new WeakMap();
function classificationIndex(rules){
 let index=ruleIndexes.get(rules);if(index?.length===rules.length)return index;
 index={length:rules.length,games:new Map(),variants:new Map()};
 for(const rule of rules){
  const game=rule.Game??rule.game,name=(rule.Name??rule.name).toUpperCase();
  let entries=index.games.get(game);if(!entries)index.games.set(game,entries=new Map());
  if(!entries.has(name))entries.set(name,rule);
  if(game==='*'&&rule.Variants){const base=classificationBaseName(name);if(!index.variants.has(base))index.variants.set(base,rule);}
 }
 ruleIndexes.set(rules,index);return index;
}
export function classificationRule(rules=[],game,name){
 if(!name)return null;
 const index=classificationIndex(rules),key=name.toUpperCase();
 return index.games.get(game)?.get(key)??index.games.get('*')?.get(key)??index.variants.get(classificationBaseName(key))??null;
}
export function layerForFace(patches,face,fallback){
 for(let i=(patches?.length??0)-1;i>=0;i--){
  const patch=patches[i];
  if(Object.hasOwn(patch,'layerOverride')&&(!patch.faces||patch.faces.includes(face)))
   return objectTypeLayers.has(patch.layerOverride)?patch.layerOverride:fallback;
 }
 return fallback;
}
export function objectDefaultLayer(type,catalog,custom=false){
 return custom||catalog.buildings.some(([id])=>id===type)?'buildings':
  catalog.trees.some(([id])=>id===type)?'plants':type==='water'?'water':'props';
}
