export function packedModelRuns(runs,cluster,draws,layer){
 const result=[];
 for(const draw of draws)for(const run of runs??[]){
  if(run.Cluster!==cluster||run.Texture!==draw.hash)continue;
  const first=Math.max(run.FirstFace,draw.first/3),end=Math.min(run.FirstFace+run.Faces,(draw.first+draw.size)/3);
  if(end>first)result.push({...run,Layer:layer,AutomaticLayer:run.AutomaticLayer||layer,FirstFace:draw.batchStart/3+first-draw.first/3,Faces:end-first});
 }
 return result;
}
export function singleModelSelection(world,entry,face,members=null){
 const run=entry.modelRuns?.find(run=>face>=run.FirstFace&&face<run.FirstFace+run.Faces);
 if(!run)return null;
 const items=[];
 for(const candidate of world.meshes.values()){
  if(members&&!members.has(candidate.mesh.userData.key))continue;
  if(['shadows','placementGround'].includes(candidate.mesh.userData.layer))continue;
  const matching=candidate.modelRuns?.filter(part=>part.Instance===run.Instance&&part.Name===run.Name);
  if(!matching?.length)continue;
  const available=candidate.faceMap&&new Set(candidate.faceMap);
  const faces=[...new Set(matching.flatMap(part=>Array.from({length:part.Faces},(_,i)=>part.FirstFace+i)))].filter(i=>!available||available.has(i));
  if(faces.length)items.push({kind:'meshPart',key:candidate.mesh.userData.key,faces,instance:run.Instance,layer:candidate.mesh.userData.layer});
 }
 if(!items.length)return null;
 const selection=items.length===1?items[0]:{kind:'multi',items};
 return {...selection,singleModel:true,modelName:run.Name,modelInstance:run.Instance};
}
export function similarAssetNames(name,names){
 // Explicit model-family tokens; never substring-match generic WALL/ROAD.
 const stem=value=>value.toUpperCase().replace(/(?:_DEINST\d+_[A-Z]\d+|_LOD\d+)+$/,'').replace(/_[0-9]+[A-Z](?=_|$)/g,'_#').replace(/_\d{2}$/,'_#');
 const family=stem(name);
 return [...new Set(names)].filter(candidate=>candidate.toUpperCase()!==name.toUpperCase()&&stem(candidate)===family).sort();
}
