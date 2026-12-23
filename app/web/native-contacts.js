import * as T from 'three';

function decode(buffer){
 const d=new DataView(buffer),u=i=>d.getUint32(i,true),f=i=>d.getFloat32(i,true),decoder=new TextDecoder();
 const banks=u(0),faces=[],surfacesByBank=new Map();
 let at=4;
 if(banks>8)throw Error('接触判定のデータが無効です');
 for(let i=0;i<banks;i++){
  const bank=Array.from(new Uint8Array(buffer,at,32),n=>n.toString(16).padStart(2,'0')).join('');
  const count=u(at+32),names=u(at+36);at+=40;
  const surfaces=Array.from({length:names},(_,n)=>decoder.decode(new Uint8Array(buffer,at+n*80,80)).split('\0')[0]);
  surfacesByBank.set(bank,surfaces);
  at+=names*80;
  for(let n=0;n<count;n++,at+=44){
   const face=u(at),flags=u(at+4),kind=flags>>>16?'wall':'floor';
   const points=Array.from({length:3},(_,j)=>[f(at+8+j*12),f(at+12+j*12),f(at+16+j*12)]);
   faces.push({id:bank+':'+face,bank,face,kind,surface:surfaces[flags&65535],points});
  }
 }
 if(at!==buffer.byteLength)throw Error('接触判定のデータが無効です');
 return {faces,surfacesByBank};
}

export class NativeContacts {
 constructor(view,host){
  this.view=view;this.host=host;this.active=false;this.faces=[];this.filter='all';
  this.root=new T.Group();this.root.visible=false;view.scene.add(this.root);
  this.materials=new Map();
  for(const [kind,color] of [['floor','#55e5a7'],['wall','#ff9b59'],['selected','#ffe187']])
   this.materials.set(kind,[false,true].map(wireframe=>new T.MeshBasicMaterial({color,wireframe,side:T.DoubleSide,
    transparent:true,opacity:wireframe?.64:.15,depthTest:false,depthWrite:false,fog:false})));
 }
 open(session){
  clearTimeout(this.timer);this.timer=null;
  this.fetching=null;this.sourceRevision=0;
  this.session=session;this.window=null;this.faces=[];this.surfacesByBank=new Map();this.status='';this.active=false;
  this.root.visible=false;this.clear();
 }
 setActive(active){
  this.active=active;this.root.visible=active;
  if(active)this.schedule();
 }
 invalidateSources(){
  this.sourceRevision=(this.sourceRevision??0)+1;this.window=null;this.schedule();
 }
 sources(){
  const current=this.view.rockport;
  const queryable=world=>world.session?.w2c||world.session?.nativeContacts;
  return [current,...this.view.linkedWorlds.values()].filter(world=>queryable(world)&&
   (!world.linked||world.wanted.size>0));
 }
 setStatus(message){
  this.status=message;
  const label=document.getElementById('native-contacts-status');if(label)label.textContent=message;
 }
 schedule(){
  if(!this.active||!this.sources().length||this.timer||this.fetching)return;
  const {focus,span}=this.view,window=this.window,radius=T.MathUtils.clamp(span*.82+28,55,285);
  if(window&&Math.abs(window.radius-radius)<window.radius*.26&&
    Math.hypot(focus.x-window.center[0],focus.z-window.center[2])<window.radius*.22&&Math.abs(focus.y-window.center[1])<45)return;
  this.timer=setTimeout(()=>{this.timer=null;this.load(radius);},130);
 }
 async read(world,center,radius,height){
  const local=world.linked?world.root.worldToLocal(new T.Vector3(...center)):new T.Vector3(...center);
  const scale=world.linked?world.root.scale.x:1;
  const reach=T.MathUtils.clamp(radius/scale,5,360),elevation=T.MathUtils.clamp(height/scale,5,300);
  const data=await this.host('mwContacts',{token:world.session.token,center:local.toArray(),radius:reach,height:elevation});
  const result=data?decode(data):{faces:[],surfacesByBank:new Map()};
  if(world.placementId)for(const face of result.faces){
   face.placement=world.placementId;face.id='world:'+face.placement+':'+face.id;
  }
  return result;
 }
 async load(radius){
  const session=this.session;
  if(!this.active)return;
  const sources=this.sources();if(!sources.length)return;
  const center=this.view.focus.toArray(),height=T.MathUtils.clamp(this.view.span*.65+45,90,300);
  const request={},revision=this.sourceRevision;this.fetching=request;
  this.setStatus('周辺の接触判定を読み込み中…');
  try{
   const rows=await Promise.allSettled(sources.map(world=>this.read(world,center,radius,height)));
   if(this.session!==session||this.fetching!==request)return;
   const loaded=rows.filter(result=>result.status==='fulfilled').map(result=>result.value);
   if(!loaded.length)throw rows[0].reason;
   this.faces=loaded.flatMap(result=>result.faces);
   this.surfacesByBank=new Map(loaded.flatMap(result=>[...result.surfacesByBank]));
   if(revision===this.sourceRevision)this.window={center,radius};
   this.update();
  }catch(error){
   if(this.session===session)this.setStatus('接触判定の読込に失敗しました。'+error.message);
   return;
  }finally{if(this.fetching===request)this.fetching=null;}
  this.schedule();
 }
 clear(){
  for(const mesh of this.root.children)if(!mesh.material.wireframe)mesh.geometry.dispose();
  this.root.clear();
 }
 update(edits=this.edits,filter=this.filter,selected=this.selected){
  this.edits=edits;this.filter=filter;this.selected=selected;
  if(!this.active)return;
  this.clear();
  const groups=new Map([['floor',[]],['wall',[]],['selected',[]]]);
  const rows=new Map(this.faces.map(face=>[face.id,face]));
  for(const [id,patch] of Object.entries(edits??{}))if(!rows.has(id)&&patch.points&&this.window&&
    (patch.placement?this.view.linkedWorlds.has(patch.placement):
     this.session?.contactBanks?.includes(patch.bank)||patch.bank===this.session?.contactBank)){
   const {center,radius}=this.window;
   if(this.pointsInEditor(patch).some(p=>Math.hypot(p[0]-center[0],p[2]-center[2])<radius))rows.set(id,{...patch,id});
  }
  for(const row of rows.values()){
   const patch=edits?.[row.id];
   if(patch?.deleted||filter!=='all'&&row.kind!==filter)continue;
   if(row.placement&&!this.view.linkedWorlds.has(row.placement))continue;
   groups.get(row.id===selected?'selected':row.kind).push({...row,points:this.pointsInEditor(patch??row)});
  }
  let count=0;
  for(const [kind,rows] of groups){
   if(!rows.length)continue;
   count+=rows.length;
   const coords=new Float32Array(rows.length*9);
   rows.forEach(({points},i)=>points.forEach((point,j)=>coords.set(point,i*9+j*3)));
   const geometry=new T.BufferGeometry();geometry.setAttribute('position',new T.BufferAttribute(coords,3));
   for(const material of this.materials.get(kind)){
    const mesh=new T.Mesh(geometry,material);
    if(!material.wireframe)mesh.userData.faces=rows;
    mesh.renderOrder=(kind==='selected'?14:9)+Number(material.wireframe);
    this.root.add(mesh);
   }
  }
  if(this.window)this.setStatus('既設 '+count.toLocaleString()+' 面 · 床は緑、壁はオレンジ');
  this.view.invalidate();
 }
 pointsInEditor(row){
  const world=this.view.linkedWorlds.get(row.placement);
  return world?row.points.map(p=>world.root.localToWorld(new T.Vector3(...p)).toArray()):row.points;
 }
 pointsInSource(row,points){
  const world=this.view.linkedWorlds.get(row.placement);
  return world?points.map(p=>world.root.worldToLocal(new T.Vector3(...p)).toArray()):points;
 }
 pick(ray){
  if(!this.root.visible)return null;
  const hit=ray.intersectObjects(this.root.children.filter(mesh=>mesh.userData.faces),false)[0];
  return hit&&{entry:hit.object.userData.faces[hit.faceIndex],distance:hit.distance};
 }
}
