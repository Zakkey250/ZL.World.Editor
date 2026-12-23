export const tabs = [
 ['roads','道路','route'],['bridges','橋梁・トンネル','construction'],['junctions','交差分岐点','git-fork'],
 ['carp','CARP','waypoints'],['contacts','接触判定','layers'],['buildings','建築','building-2'],['props','小道具','traffic-cone'],
 ['terrain','地形','mountain'],['trees','植生','trees'],['linear','歩道・壁','construction'],['assemblies','アセンブリ','boxes'],['agent','AI 範囲','crosshair'],['settings','設定','settings-2']
];
const baseRoads=[
 ['street','生活道路',2,3.4,1,'小型'],['alley','路地',2,2.55,1,'小型'],
 ['oneway','一方通行',1,4,0,'小型'],['gravel','未舗装路',2,3,1,'小型'],
 ['pedestrian','歩行者街路',1,6,0,'歩行・自転車'],['footpath','歩道専用路',1,3,0,'歩行・自転車'],
 ['cycleway','自転車道',2,1.55,1,'歩行・自転車'],
 ['avenue','大通り',4,3.4,2,'中型'],['highway','6車線幹線',6,3.6,3,'大型'],
 ['ramp','高速ランプ',1,4,0,'高速'],['roundway','環状車道',1,4.25,0,'小型'],
 ['busway','バス専用道路',2,3.4,1,'公共交通'],['tramway','路面電車専用路',2,3,1,'公共交通'],
 ['parkingLane','駐車場内通路',2,3,1,'駐車'],
 ['parkingAngle','斜列駐車通路',2,3.25,1,'駐車'],['parkingWide','両側駐車通路',2,3.7,1,'駐車'],
 ['gravelOne','一方通行の未舗装路',1,3.5,0,'小型'],['alleyOne','一方通行の路地',1,3.25,0,'小型'],
 ['pedestrianOne','小型歩行者街路',1,3.8,0,'歩行・自転車'],
 ...[['one','1車線一方通行',1,0],['two','2車線',2,1],['divided','中央分離帯付き',2,1],
  ['alley','駐車路地',2,1],['oneAlley','一方通行の駐車路地',1,0],['four','4車線',4,2]]
  .flatMap(([id,label,lanes,back])=>['直角','斜列'].map((style,index)=>[
   'park-'+id+'-'+index,label+'・'+style+'駐車',lanes,id.includes('alley')?2.65:3.4,back,'駐車'
  ])),
];
const variants=[
 ...[[2,1],[3,1],[3,2],[4,0]].map(([a,b])=>[a,b,'小型']),
 ...[[4,1],[4,3],[5,1],[5,2],[5,3],[5,4],[6,0]].map(([a,b])=>[a,b,'中型']),
 ...[[6,1],[6,2],[6,4],[6,5],[7,2],[7,3],[7,4],[7,5],[8,0],[8,2],[8,3],[8,4],[8,5],[8,6],[10,0],[10,5],[12,6]].map(([a,b])=>[a,b,'大型']),
 ...[1,2,3,4,5,6,7,8].flatMap(n=>[[n,0,'高速'],...(n>1?Array.from({length:n-1},(_,i)=>[n,i+1,'高速']):[])])
].map(([lanes,back,category],i)=>[
 'road-'+i,category==='高速'?'高速 '+lanes+'車線':lanes+'車線 '+(back?'双方向':'一方通行'),
 lanes,category==='高速'?3.65:3.4,back,category
]);
const structures=[
 ['bridge','桁橋',2,3.5,1,'橋梁','bridge'],
 ['slabRoad','スラブ付き道路',2,3.5,1,'橋梁','bridge'],
 ['viaduct','高架道路',4,3.5,2,'橋梁','bridge'],
 ['archbridge','アーチ橋',4,3.5,2,'橋梁','bridge'],
 ['suspension','吊橋',6,3.65,3,'橋梁','bridge'],
 ['tunnel','トンネル',2,3.5,1,'トンネル','tunnel'],
 ['tunnel4','4車線トンネル',4,3.5,2,'トンネル','tunnel'],
 ['twinTunnel','一方通行トンネル',3,3.5,0,'トンネル','tunnel'],
 ['shieldTunnel','シールドトンネル',2,3.5,1,'トンネル','tunnel'],
 ['shieldTunnel4','4車線シールドトンネル',4,3.5,2,'トンネル','tunnel'],
 ['archedTunnel','アーチトンネル',2,3.5,1,'トンネル','tunnel'],
 ['boxTunnel','ボックストンネル',4,3.5,2,'トンネル','tunnel'],
 ['horseshoeTunnel','馬蹄形トンネル',3,3.5,0,'トンネル','tunnel'],
 ['cutFill','掘割道路',4,3.5,2,'掘割','cut']
];
const barriers=[
 ['fence','金網フェンス',1,.13,0,'フェンス','fence'],
 ['railFence','柵',1,.15,0,'フェンス','fence'],
 ['masonryWall','組積壁',1,.28,0,'壁','fence']
];
const card=([id,name,lanes,,back,category])=>[id,name,back?(`${lanes-back} ＋ ${back} 車線`):(`${lanes} 車線 →`),category];
export const catalog = {
 roads:[...baseRoads,...variants.filter(([id])=>id!=='road-0')].map(card),
 bridges:structures.map(card),
 junctions:[['tee','T字交差点','3方向'],['cross','十字交差点','4方向'],
  ['roundaboutSmall','小型ラウンドアバウト','直径18 m'],['roundabout','環状交差点','直径30 m'],['roundaboutLarge','大型環状交差点','直径48 m'],
  ['roundaboutXL','特大型環状交差点','直径68 m'],['culdesac','転回広場','袋小路'],['diamond','ダイヤモンド型','立体交差'],['clover','クローバー型','立体交差']],
 carp:[['point','経路ノード','リンクを作成']],
 buildings:[['station','サービスステーション','店舗'],['warehouse','港湾倉庫','産業'],['house','海辺の住宅','住宅'],['office','管理事務所','業務'],['tower','給水塔','設備']],
 props:[['cones','ロードコーン','工事'],['lamp','街路灯','照明'],['container','コンテナ','貨物'],['barrier','バリケード','工事']],
 terrain:[['groundPatch','新規地面','造成'],['raise','隆起','造形'],['cut','切削','造形'],['level','整地','造形'],['smooth','平滑化','造形'],['slope','勾配','造形'],['grass','草地','ペイント'],['earth','土砂','ペイント'],['rock','岩肌','ペイント'],['water','水面','配置']],
 linear:[['footpath','歩道専用路','歩行者'],...barriers.map(([id,name,,,,kind])=>[id,name,kind])],
 trees:[['pine','モミ','針葉樹'],['oak','広葉樹','落葉樹'],['shrub','低木','灌木']]
};
export const profiles=Object.fromEntries([...baseRoads,...variants,...structures,...barriers].map(([id,,lanes,width,back,category,structure])=>
 [id,[lanes,width,back,structure,category]]));
export const footprints = {station:[17,12],warehouse:[20,12],house:[9,8],office:[12,9],tower:[8,8],container:[6.1,2.45],lamp:[1,1],cones:[2,2],barrier:[4,1],pine:[3,3],oak:[5,5],shrub:[2,2],water:[24,24]};
export const uid = () => crypto.randomUUID();
export const mix = (a,b,t)=>a.map((v,i)=>v+(b[i]-v)*t);
export const distance = (a,b)=>Math.hypot(a[0]-b[0],a[2]-b[2]);
export const length3 = (a,b)=>Math.hypot(...a.map((v,i)=>v-b[i]));
export function blank(name='無題のワールド', landscape='plain') {
 return {format:'zl-world',version:1,name,landscape,nodes:{},roads:[],objects:[],strokes:[],paths:[],models:{},nativeEdits:{},carpEdits:{},carpDrafts:[],carpProfiles:{},carpTraffic:{},routePermissions:{},routePositions:{},grid:4,
  groups:[],junctions:{},textures:{},groundMaterial:null,meshPatches:[],groundPatches:[],tunnelRoofs:[],contacts:[],contactBindings:[],nativeContacts:{},worldAssemblies:[]};
}
export function coast(x) { return 69+15*Math.sin(x/64)+7*Math.sin(x/27); }
export function baseHeight(w,x,z){
 if(w.landscape!=='coast') return w.floor??0;
 const shore=coast(x)-z;
 if(shore<8) return Math.max(-15,(shore-8)*0.55);
 const hills=Math.max(0,-z-40)*0.16;
 return hills*(1+0.62*Math.sin(x/52)+0.23*Math.sin(z/19))+0.15*Math.sin(x/31)*Math.sin(z/19);
}
export function terrainAt(w,x,z,patch=null,base=null) {
 let h=base??patch?.height??baseHeight(w,x,z);
 for(const s of w.strokes){
  if((s.patch??null)!==(patch?.id??null))continue;
  const t=s.end?slopeParameter(x,z,s):0;
  const dx=x-s.x-(s.end?s.end[0]-s.x:0)*t,dz=z-s.z-(s.end?s.end[2]-s.z:0)*t;
  const d=(s.shape==='square'?Math.max(Math.abs(dx),Math.abs(dz)):Math.hypot(dx,dz))/s.radius;
  if(d>=1) continue;
  const f=(1-d*d)**(s.shape==='soft'?3:2)*s.strength;
  if(s.kind==='slope'||s.kind==='level'||s.kind==='smooth'){
   const height=s.height+(s.end?s.end[1]-s.height:0)*t;
   h+=(height-h)*Math.min(1,f);
  }
  if(s.kind==='raise') h+=f*4;
  if(s.kind==='cut') h-=f*4;
 }
 return h;
}
function slopeParameter(x,z,s){
 const dx=s.end[0]-s.x,dz=s.end[2]-s.z,length=dx*dx+dz*dz;
 return length?Math.max(0,Math.min(1,((x-s.x)*dx+(z-s.z)*dz)/length)):0;
}
export function brushDistance(x,z,s){
 return (s.shape==='square'?Math.max(Math.abs(x-s.x),Math.abs(z-s.z)):Math.hypot(x-s.x,z-s.z))/s.radius;
}
export function controls(w,r){
 const a=w.nodes[r.a],b=w.nodes[r.b];
 return [a,r.c1??mix(a,b,1/3),r.c2??mix(a,b,2/3),b];
}
export function cubic(c,t){
 const a=mix(c[0],c[1],t), b=mix(c[1],c[2],t), d=mix(c[2],c[3],t);
 return mix(mix(a,b,t),mix(b,d,t),t);
}
export function roadPosition(w,r,t,c=controls(w,r)){
 const p=cubic(c,t), profile=r.groundProfile;
 if(profile?.length>1){
  const at=Math.max(0,Math.min(1,t))*(profile.length-1),i=Math.floor(at);
  p[1]+=profile[i]+((profile[i+1]??profile[i])-profile[i])*(at-i);
 }
 return p;
}
export function roadFinish(road,category=profiles[road.type]??profiles.street){
 const standard=category[4]==='駐車'?'parking':({busway:'bus',tramway:'tram',cycleway:'bike'})[road.type]??'normal';
 return road.finish&&road.finish!=='normal'?road.finish:standard;
}
export function roadLaneSplit(r,lanes){
 const back=backwardLanes(r),scaled=Math.round(lanes*back/r.lanes);
 const backward=back>0&&back<r.lanes&&lanes>1?Math.min(lanes-1,Math.max(1,scaled)):scaled;
 return {forward:lanes-backward,backward};
}
export function roadSectionDefaults(road){
 const category=profiles[road.type]??profiles.street,finish=roadFinish(road,category),walls=roadWalls(road);
 const walk=road.walkWidth??(road.type==='footpath'?0:category[4]==='高速'?.8:finish==='wideWalk'?3:1.35);
 const side=road.sideWidth??(road.type==='footpath'?0:finish==='parking'?5:['bike','bus','grassed','trees'].includes(finish)?2.55:.4);
 const medianType=road.medianType??'none';
 const median=medianType==='none'?0:road.medianWidth??2;
 return {lanes:road.lanes,width:road.lanes*road.laneWidth,backward:backwardLanes(road),median,
  medianHeight:medianType==='zebra'||!median?0:medianType==='barrier'?Math.max(.3,road.medianHeight??.2):road.medianHeight??.2,
  walkLeft:road.walkLeft===false?0:walk,walkRight:road.walkRight===false?0:walk,walkHeight:road.walkHeight??.10,side,
  wallHeightL:walls.left?walls.height:0,wallHeightR:walls.right?walls.height:0,shift:0,
  clearance:road.type==='boxTunnel'?6.25:road.type.startsWith('shieldTunnel')?5.16:['archedTunnel','horseshoeTunnel'].includes(road.type)?5.3:5.2};
}
const nodeSectionKey=end=>end==='a'?'nodeSectionA':'nodeSectionB';
const nodeSectionFields=[['forward',0,7],['backward',0,7],['width',1,160],['median',0,60],['walk',0,30],['clearance',3.5,30]];
const legacyNodeSection=(road,end)=>road.sections?.find(s=>s.at===(end==='a'?0:1));
export function roadNodeOverrides(road,end){
 const old=legacyNodeSection(road,end),current=road[nodeSectionKey(end)];
 if(!old)return current??{};
 const back=old.backward??roadLaneSplit(road,old.lanes).backward;
 return {forward:old.lanes-back,backward:back,width:old.width+(old.median??roadSectionDefaults(road).median),
  median:old.median,walk:old.walkLeft==null&&old.walkRight==null?undefined:Math.max(old.walkLeft??0,old.walkRight??0),
  clearance:old.clearance,...current};
}
export function roadSectionStops(r,t){
 const base=roadSectionDefaults(r);
 const sections=[...(r.sections??[])];
 if(r.nodeSectionA&&sections[0]?.at!==0)sections.unshift({at:0});
 if(r.nodeSectionB&&sections.at(-1)?.at!==1)sections.push({at:1});
 const after=sections.findIndex(s=>s.at>=t);
 const resolve=(s,at)=>{
  if(!s)return {...base,at};
  const result=Object.fromEntries([...Object.keys(base).map(key=>[key,s[key]??(key==='backward'&&s.lanes!=null?roadLaneSplit(r,s.lanes).backward:base[key])]),['at',s.at]]);
  const node=s.at===0?r.nodeSectionA:s.at===1?r.nodeSectionB:null;
  if(!node)return result;
  const lane=(key,count,standard)=>Object.hasOwn(node,key)?node[key]??standard:count;
  result.backward=lane('backward',result.backward,base.backward);
  result.lanes=result.backward+lane('forward',(s.lanes??base.lanes)-(s.backward??(s.lanes==null?base.backward:roadLaneSplit(r,s.lanes).backward)),base.lanes-base.backward);
  const median=Object.hasOwn(node,'median')?node.median??base.median:result.median;
  const standardWidth=result.lanes*r.laneWidth+median;
  const total=Object.hasOwn(node,'width')?node.width??standardWidth:s.width!=null?s.width+(s.median??base.median):standardWidth;
  result.median=Math.max(0,Math.min(median,total-.5));
  result.width=total-result.median;
  if(Object.hasOwn(node,'walk')){
   result.walkLeft=node.walk!=null&&r.walkLeft!==false?node.walk:base.walkLeft;
   result.walkRight=node.walk!=null&&r.walkRight!==false?node.walk:base.walkRight;
  }
  if(Object.hasOwn(node,'clearance'))result.clearance=node.clearance??base.clearance;
  return result;
 };
 const b=resolve(after<0?null:sections[after],1);
 const a=after>=0&&b.at===t?b:resolve(after<0?sections.at(-1):sections[after-1],0);
 const v=b.at===a.at?0:(t-a.at)/(b.at-a.at);
 return [a,b,v*v*(3-2*v)];
}
export function roadSection(r,t){
 const [a,b,f]=roadSectionStops(r,t),section={};
 for(const key of Object.keys(a))if(key!=='at')section[key]=a[key]+(b[key]-a[key])*f;
 return section;
}
export function setRoadSection(r,t,values){
 r.sections=[...(r.sections??[]).filter(s=>Math.abs(s.at-t)>1e-7),{...values,at:t}].sort((a,b)=>a.at-b.at);
}
export function roadNodeArms(world,road,end){
 const id=road[end];
 return world.roads.filter(r=>(r.a===id||r.b===id)&&profiles[r.type]?.[3]!=='fence').map(r=>{
  const end=r.a===id?'a':'b';
  return {road:r,end,heading:roadHeading(world,r,end)};
 });
}
export function setRoadNodeSection(world,road,end,changes,beforeCommit=()=>{}){
 const arms=roadNodeArms(world,road,end),heading=arms[0].heading+(arms[0].end==='b'?Math.PI:0);
 const changesByArm=[];
 for(const arm of arms.length>=3?arms.filter(arm=>arm.road===road):arms){
  const key=nodeSectionKey(arm.end),overrides={...arm.road[key]},legacy=roadNodeOverrides(arm.road,arm.end);
  const aligned=Math.cos(arm.heading-heading)>=0;
  for(const [name,value] of Object.entries(changes)){
   const field=aligned?name:name==='backward'?'forward':name==='forward'?'backward':name;
   if(value!=null)overrides[field]=value;
   else if(legacyNodeSection(arm.road,arm.end)&&legacy[field]!=null)overrides[field]=null;
   else if(overrides[field]!==null)delete overrides[field];
  }
  const candidate={...arm.road,[key]:overrides};
  if(roadSection(candidate,arm.end==='a'?0:1).lanes<1)return false;
  changesByArm.push([arm.road,key,overrides]);
 }
 beforeCommit();
 for(const [road,key,overrides] of changesByArm){
  if(Object.keys(overrides).length)road[key]=overrides;
  else delete road[key];
 }
 return true;
}
export function roadMedianType(r){
 if(r.medianType&&r.medianType!=='none')return r.medianType;
 return r.nodeSectionA?.median>0||r.nodeSectionB?.median>0||r.sections?.some(s=>s.median>0)?'zebra':'none';
}
export const phasedRoadSurfaces=['road','centerLane','zebra','walkL','walkR','sideL','sideR'];
export function roadTexturePeriod(road,slot){
 const period=road.materials?.[slot]?.tileAlong;
 if(period>0)return period;
 if(slot==='zebra')return 4;
 if(slot==='centerLane'||slot.startsWith('side'))return roadTexturePeriod(road,'road');
 return road.frsTextureLength??32;
}
export function road(w,a,b,type='street',c1=null,c2=null){
 const [lanes,laneWidth]=profiles[type];
 const r={id:uid(),a,b,type,c1,c2,lanes,laneWidth,markings:!['gravel','gravelOne','alley','alleyOne','pedestrian','pedestrianOne','footpath','cycleway'].includes(type),
  drape:w.landscape!=='source'&&!profiles[type][3]};
 w.roads.push(r);return r;
}
export function backwardLanes(r){
 const profile=profiles[r.type];
 return Math.max(0,Math.min(r.lanes,r.backward??(profile?.[2]===0?0:r.lanes===profile?.[0]?profile[2]:Math.floor(r.lanes/2))));
}
export function roadMarkings(r){
 return r.markings&&(!r.materials?.road||r.materialMarkings===true);
}
export function roadCenterLine(r){
 const defaultEnabled=Boolean(r.materials?.centerLine)||((!r.medianType||r.medianType==='none')&&roadMarkings(r));
 return (r.centerLineEnabled??defaultEnabled)?r.centerLine??'solid':'none';
}
export const medianTypes=[['none','なし'],['zebra','センターゼブラ'],['concrete','コンクリート島'],['grass','植栽帯'],['barrier','コンクリートバリア']];
export const bankModes=[['off','なし'],['auto','自動'],['fixed','固定']];
export const roadWallStyles=[['flat','平面壁'],['guardrail','ガードレール'],['model','モデルを並べる'],['collision','接触判定のみ']];
export function roadWalls(r){
 const cut=profiles[r.type]?.[3]==='cut',standard=cut||r.finish==='barrier';
 const style=r.wallStyle??'flat';
 return {left:r.wallLeft??standard,right:r.wallRight??standard,style,
  height:r.wallHeight??(style==='guardrail'?.8:cut?3.4:2.6),spacing:r.wallModelSpacing??4,turn:r.wallModelTurn??0};
}
export function roadHeading(w,r,end){
 const [a,b,c,d]=controls(w,r),[p,q]=end==='a'?[a,b]:[c,d];
 const dx=q[0]-p[0],dz=q[2]-p[2];
 return Math.atan2(Math.hypot(dx,dz)>1e-6?-dz:a[2]-d[2],Math.hypot(dx,dz)>1e-6?dx:d[0]-a[0]);
}
function endpointSlope(w,r,end){
 const c=controls(w,r),start=end==='a',pivot=c[start?0:3],handle=c[start?1:2],sign=start?1:-1;
 const profile=r.groundProfile,last=(profile?.length??1)-1;
 const adjustment=last>0?(start?profile[1]-profile[0]:profile[last]-profile[last-1])*last/3:0;
 return {pivot,sign,adjustment,vector:handle.map((v,i)=>sign*(v-pivot[i])+(i===1?adjustment:0))};
}
export function roadPitch(w,r,end){
 const {vector:[x,y,z]}=endpointSlope(w,r,end);
 return Math.atan2(y,Math.hypot(x,z));
}
export function tiltRoadNode(w,r,end,delta){
 const id=r[end],peers=w.roads.filter(item=>profiles[item.type]?.[3]!=='fence'&&(item.a===id||item.b===id));
 const heading=roadHeading(w,r,end),affected=[];
 for(const item of peers){
  if(item!==r&&peers.length!==2)continue;
  const key=item===r?end:item.a===id?'a':'b';
  const alignment=Math.cos(roadHeading(w,item,key)-heading);
  if(item!==r&&Math.abs(alignment)<.996)continue;
  const {pivot,sign,adjustment,vector:[x,y,z]}=endpointSlope(w,item,key);
  const angle=Math.max(-Math.PI*4/9,Math.min(Math.PI*4/9,Math.atan2(y,Math.hypot(x,z))+delta*Math.sign(alignment)));
  const bearing=roadHeading(w,item,key),length=Math.max(.01,Math.hypot(x,y,z)),across=length*Math.cos(angle);
  item[key==='a'?'c1':'c2']=[pivot[0]+sign*across*Math.cos(bearing),pivot[1]+sign*(length*Math.sin(angle)-adjustment),pivot[2]-sign*across*Math.sin(bearing)];
  item.manualGrade=true;item.drape=false;affected.push(item);
 }
 return affected;
}
export function rotateRoadNode(w,id,angle){
 const pivot=w.nodes[id],cos=Math.cos(angle),sin=Math.sin(angle);
 for(const r of w.roads)for(const [end,key,index] of [['a','c1',1],['b','c2',2]]){
  if(r[end]!==id)continue;
  const p=controls(w,r)[index],x=p[0]-pivot[0],z=p[2]-pivot[2];
  r[key]=[pivot[0]+x*cos+z*sin,p[1],pivot[2]-x*sin+z*cos];
 }
}
export function setNodeBank(w,r,end,value){
 const heading=roadHeading(w,r,end);
 for(const arm of roadNodeArms(w,r,end)){
  const key=arm.end==='a'?'bankStart':'bankEnd';
  if(value==null)delete arm.road[key];
  else arm.road[key]=value*(Math.cos(heading-arm.heading)>=0?1:-1);
 }
}
export function node(w,p){ const id=uid();w.nodes[id]=p;return id; }
export function split(w,r,t,sharedNode=null) {
 const original=controls(w,r),[a,b,c,d]=original, ab=mix(a,b,t), bc=mix(b,c,t), cd=mix(c,d,t), left=mix(ab,bc,t),right=mix(bc,cd,t);
 const mid=sharedNode??node(w,roadPosition(w,r,t,original)), joint=w.nodes[mid];
 const transition=r.sections?.length||r.nodeSectionA||r.nodeSectionB?roadSection(r,t):null;
 const copy={...structuredClone(r),id:uid(),a:mid,c1:right,c2:cd};
 delete copy.bankStart;delete r.bankEnd;
 delete copy.nodeSectionA;delete r.nodeSectionB;
 if(transition){
  const sections=r.sections??[];
  copy.sections=[{...transition,at:0},...sections.filter(s=>s.at>t).map(s=>({...s,at:(s.at-t)/(1-t)}))];
  r.sections=[...sections.filter(s=>s.at<t).map(s=>({...s,at:s.at/t})),{...transition,at:1}];
 }
 if(r.groundProfile){
  const resample=(from,to,ctrl)=>{
   const count=Math.max(2,Math.ceil(r.groundProfile.length*(to-from)));
   return Array.from({length:count},(_,i)=>{
    const u=i/(count-1);
    return i===0||i===count-1?0:roadPosition(w,r,from+(to-from)*u,original)[1]-cubic(ctrl,u)[1];
   });
  };
  copy.groundProfile=resample(t,1,[joint,right,cd,d]);
  r.groundProfile=resample(0,t,[a,ab,left,joint]);
 }
 const armSettings=w.junctions?.[r.b]?.arms;
 if(armSettings&&Object.hasOwn(armSettings,r.id)){armSettings[copy.id]=armSettings[r.id];delete armSettings[r.id];}
 w.roads.push(copy);Object.assign(r,{b:mid,c1:ab,c2:left});return mid;
}
export function moveNode(w,id,p){
 const prev=w.nodes[id];
 for(const r of w.roads) for(const [end,handle] of [['a','c1'],['b','c2']])
  if(r[end]===id && r[handle]) r[handle]=r[handle].map((v,i)=>v+p[i]-prev[i]);
 w.nodes[id]=p;
}
export function closestRoad(w,p,{height=Infinity,filter=()=>true}={}){
 let best=null;
 for(const r of w.roads){
  if(!filter(r))continue;
  const c=controls(w,r), steps=Math.min(160,Math.max(8,Math.ceil((distance(c[0],c[1])+distance(c[1],c[2])+distance(c[2],c[3]))/5)));
  let a=roadPosition(w,r,0,c);
  for(let i=1;i<=steps;i++){
   const b=roadPosition(w,r,i/steps,c),dx=b[0]-a[0],dz=b[2]-a[2],len=dx*dx+dz*dz;
   const f=len?Math.max(0,Math.min(1,((p[0]-a[0])*dx+(p[2]-a[2])*dz)/len)):0;
   const q=mix(a,b,f),d=distance(q,p);
   if(Math.abs(q[1]-p[1])<=height+.2&&(!best||d<best.d)){
    let lo=(i-1)/steps,hi=i/steps;
    for(let step=0;step<13;step++){
     const l=(lo*2+hi)/3,h=(lo+hi*2)/3;
     if(distance(roadPosition(w,r,l,c),p)<distance(roadPosition(w,r,h,c),p))hi=h;else lo=l;
    }
    const exact=[(i-1)/steps,(lo+hi)/2,i/steps].map(t=>({t,p:roadPosition(w,r,t,c)}))
     .filter(h=>Math.abs(h.p[1]-p[1])<=height).sort((x,y)=>distance(x.p,p)-distance(y.p,p))[0];
    if(exact&&(!best||distance(exact.p,p)<best.d))best={r,...exact,d:distance(exact.p,p),yaw:Math.atan2(-dz,dx)};
   }
   a=b;
  }
 }
 return best;
}
export function place(w,type,p,rotation=0,scale=1){
 const ob={id:uid(),type,p,rotation,scale};w.objects.push(ob);return ob;
}
export function demo(){
 const w=blank('Seabrook Coast','coast');
 const map=new Map();
 function n(x,z){const key=[x,z].join();if(!map.has(key))map.set(key,node(w,[x,terrainAt(w,x,z),z]));return map.get(key);}
 function seg(x,z,xx,zz,type='street',c1,c2){
  return road(w,n(x,z),n(xx,zz),type,c1&&[c1[0],0,c1[1]],c2&&[c2[0],0,c2[1]]);
 }
 seg(-245,42,-86,4,'avenue',[-173,42],[-126,4]);seg(-86,4,-12,4,'avenue');seg(-12,4,66,6,'avenue');
 seg(66,6,208,-12,'avenue',[106,7],[172,-22]);seg(208,-12,340,21,'avenue');
 seg(-86,4,-86,-31);seg(-86,-31,-12,-31);seg(-12,-31,66,-31);seg(66,-31,66,6);seg(-12,-31,-12,4);
 seg(-12,4,-12,43);seg(-12,43,66,43);seg(66,43,66,6);
 seg(-86,-31,-155,-47,'street',[-107,-31],[-131,-50]);seg(66,-31,152,-42,'street',[101,-31],[123,-57]);
 let seed=72531;
 const rand=()=>{seed=(Math.imul(1664525,seed)+1013904223)>>>0;return seed/4294967296;};
 const add=(type,x,z,rot=0,s=1)=>place(w,type,[x,terrainAt(w,x,z),z],rot,s);
 for(const [k,x,z,r] of [['station',-42,-10,0],['office',-69,-13,0],['warehouse',13,27,0],['warehouse',40,27,0],['tower',80,26,0],['office',49,-11,0],['station',95,-9,0],['house',-68,-43,3.14],['house',-47,-45,3.14],['house',-26,-44,3.14],['house',5,-45,3.14],['house',24,-46,3.14],['house',43,-46,3.14]])add(k,x,z,r);
 for(let i=0;i<24;i++)add('container',-3+Math.floor(i/3)*8,52+i%3*3,0,1);
 for(let x=-145;x<185;x+=16){const hit=closestRoad(w,[x,0,5]);if(hit&&hit.d<14)add('lamp',hit.p[0],hit.p[2]+8,0);}
 const lines=w.roads.map(r=>{const c=controls(w,r);return Array.from({length:40},(_,i)=>cubic(c,i/39));});
 for(let i=0;i<1450;i++){
  const x=(rand()-.5)*610,z=rand()*380-240;
  if(z>coast(x)-7 || (x>-94 && x<85 && z>-51 && z<61))continue;
  if(lines.some(l=>l.some(p=>Math.hypot(p[0]-x,p[2]-z)<10)))continue;
  const type=rand()<.57?'pine':rand()<.85?'oak':'shrub';
  add(type,x,z,rand()*6.28,(.66+rand()*.87)*(z<-60?1.35:1));
 }
 return w;
}
export function importFrs(frs,name){
 const w=blank(name,'source'); w.frsEntries=frs.entries;
 for(const text of frs.roads){
  const lines=text.trim().split(/\r?\n/).map(l=>l.trim().split(/\s+/));
  if(!['1','2'].includes(lines[0][1])) throw Error('未対応の FRSROADS バージョンです。');
  const map=new Map(), headings=new Map(), adj=new Map();
  for(const v of lines.filter(l=>l[0]==='node')){
   const id=node(w,[+v[2],+v[4],-v[3]]);map.set(v[1],id);adj.set(id,[]);
   if(+v[5])headings.set(id,+v[6]*Math.PI/180);
  }
  const segs=lines.filter(l=>l[0]==='segment');
  const records=new Map();
  for(const line of lines)if(['median','clearance','walkwidth','lanes','endshift','structure'].includes(line[0])){
   if(!records.has(line[1]))records.set(line[1],{});
   records.get(line[1])[line[0]]=line;
  }
  for(const v of segs){const a=map.get(v[2]),b=map.get(v[3]);if(!a||!b)throw Error('FRS 道路の接続先が見つかりません。');adj.get(a).push(b);adj.get(b).push(a);}
  function handle(id,other,l,dy){
   const a=w.nodes[id],b=w.nodes[other];let dx=b[0]-a[0],dz=b[2]-a[2];
   if(headings.has(id)){const h=headings.get(id),x=Math.cos(h),z=-Math.sin(h),sign=x*dx+z*dz<0?-1:1;dx=x*sign;dz=z*sign;}
   else if(adj.get(id).length===2){const prev=w.nodes[adj.get(id).find(n=>n!==other)];if(prev){dx=b[0]-prev[0];dz=b[2]-prev[2];}}
   const d=Math.hypot(dx,dz)||1;return [a[0]+l*dx/d,a[1]+dy,a[2]+l*dz/d];
  }
  for(const v of segs){
   const a=map.get(v[2]),b=map.get(v[3]),p=w.nodes[a],q=w.nodes[b],l=distance(p,q)/3,rise=(q[1]-p[1])/3;
   // Column 27 is lamp strength. The two handles and bridge flag follow it.
   const type=+v[65]?(+v[65]===2?'archedTunnel':'boxTunnel'):
    +v[30]?'bridge':(+v[4]+ +v[5]>2?'avenue':'street');
   const r=road(w,a,b,profiles[type]?type:'boxTunnel',handle(a,b,+v[28]>0?+v[28]:l,+v[57]?+v[58]:rise),
    handle(b,a,+v[29]>0?+v[29]:l,+v[59]?+v[60]:-rise));
   r.lanes=+v[4]+ +v[5];r.laneWidth=+v[6];r.forward=+v[4];r.backward=+v[5];
   if(Number.isFinite(+v[10]))r.walkWidth=Math.max(0,Math.min(20,+v[10]));
   if(Number.isFinite(+v[11]))r.walkHeight=Math.max(0,Math.min(2,+v[11]));
   r.sideWidth=0;
   if(v[45]!=null)r.walkLeft=+v[45]!==0;
   if(v[46]!=null)r.walkRight=+v[46]!==0;
   if(v[13]!=null)r.wallLeft=+v[13]!==0;
   if(v[14]!=null)r.wallRight=+v[14]!==0;
   if(Number.isFinite(+v[15]))r.wallHeight=Math.max(0,Math.min(30,+v[15]));
   if(Number.isFinite(+v[17]))r.wallTextureLength=Math.max(.05,Math.min(500,+v[17]));
   if(roadWallStyles[+v[47]])r.wallStyle=roadWallStyles[+v[47]][0];
   if(v[48]&&v[48]!=='-')r.frsWallModel=v[48];
   if(Number.isFinite(+v[49]))r.wallModelSpacing=Math.max(.5,Math.min(500,+v[49]));
   if(Number.isFinite(+v[50]))r.wallModelTurn=Math.max(-360,Math.min(360,+v[50]));
   if(medianTypes[+v[41]]&&+v[41]>0){
    r.medianType=medianTypes[+v[41]][0];
    r.medianWidth=Math.max(.3,Math.min(60,+v[42]||2));
    r.medianHeight=Math.max(0,Math.min(3,Number.isFinite(+v[43])?+v[43]:.2));
   }
   if(bankModes[+v[37]]&&+v[37]>0){
    r.bankMode=bankModes[+v[37]][0];
    r.bankMax=Math.max(0,Math.min(45,Number.isFinite(+v[38])?+v[38]:10));
    r.designSpeed=Math.max(0,Math.min(400,Number.isFinite(+v[39])?+v[39]:120));
    r.bankAngle=Math.max(-45,Math.min(45,+v[40]||0));
   }
   if(+v[61]>=5&&+v[61]<=500)r.taperLength=+v[61];
   const refs={road:v[9],centerLane:v[8],walkL:v[12],walkR:v[12],wallL:v[16],wallR:v[16],median:v[44],zebra:v[44],bridge:v[34],bridgePillar:v[35],tunnel:v[67]};
   r.frsTextureNames=Object.fromEntries(Object.entries(refs).filter(([,id])=>id&&id!=='-'));
   if(+v[7]>0)r.frsTextureLength=+v[7];
   const profile=records.get(v[1])??{};
   if(+profile.structure?.[2]>=0&&+profile.structure[2]<=20)r.wallThickness=+profile.structure[2];
   const pair=(key,i)=>+profile[key]?.[2+2*i]?+profile[key][3+2*i]:undefined;
   for(const at of [0,1]){
    const forward=pair('lanes',at)??r.forward,backward=pair('lanes',at+2)??r.backward,lanes=forward+backward;
    const median=pair('median',at),walk=pair('walkwidth',at),clearance=pair('clearance',at)??(+v[66]>0?+v[66]:undefined);
    const shift=at&&profile.endshift?+profile.endshift[2]:Number.isFinite(+v[62])?+v[62]:undefined;
    const width=+v[73+at]-(median??r.medianWidth??0);
    if(median>0&&!r.medianType){r.medianType='zebra';r.medianWidth=0.3;}
    if(median!=null||walk!=null||clearance!=null||shift||lanes!==r.lanes||backward!==r.backward||width>0)
     setRoadSection(r,at,{lanes,backward,width:width>0?width:lanes*r.laneWidth,median,
      walkLeft:r.walkLeft===false?0:walk,walkRight:r.walkRight===false?0:walk,clearance,shift});
   }
  }
 }
 const all=Object.values(w.nodes);w.floor=all.length?all.reduce((m,p)=>Math.min(m,p[1]),Infinity)-1:0;
 return w;
}
export function validate(w){
 const ok=p=>Array.isArray(p)&&p.length===3&&p.every(Number.isFinite);
 if(w?.format!=='zl-world'||w.version!==1||!w.nodes||!w.models||!w.nativeEdits||typeof w.name!=='string'||!['plain','coast','source'].includes(w.landscape))throw Error('この ZL プロジェクト形式には対応していません。');
 if(!Object.values(w.nodes).every(ok)||!Array.isArray(w.roads)||w.roads.some(r=>!w.nodes[r.a]||!w.nodes[r.b]||!profiles[r.type]||!Number.isInteger(r.lanes)||r.lanes<1||r.lanes>32||!(r.laneWidth>0&&r.laneWidth<50)||[r.c1,r.c2].some(p=>p!=null&&!ok(p))))throw Error('道路データが破損しています。');
 if(w.roads.some(r=>r.groundProfile!=null&&(!Array.isArray(r.groundProfile)||r.groundProfile.length<2||r.groundProfile.length>1025||!r.groundProfile.every(Number.isFinite))))throw Error('道路の接地データが破損しています。');
 const sectionRanges=[['median',0,60],['medianHeight',0,3],['walkLeft',0,20],['walkRight',0,20],['walkHeight',0,2],
  ['side',0,18],['wallHeightL',0,30],['wallHeightR',0,30],['shift',-100,100],['clearance',.5,30]];
 if(w.roads.some(r=>r.sections!=null&&(!Array.isArray(r.sections)||r.sections.some((s,i)=>!s||!Number.isFinite(s.at)||s.at<0||s.at>1||i&&s.at<=r.sections[i-1].at||
  !Number.isFinite(s.lanes)||s.lanes<1||s.lanes>32||!Number.isFinite(s.width)||s.width<=0||s.width>1600||
  s.backward!=null&&(!Number.isFinite(s.backward)||s.backward<0||s.backward>s.lanes)||
  sectionRanges.some(([key,min,max])=>s[key]!=null&&(!Number.isFinite(s[key])||s[key]<min||s[key]>max))))))throw Error('道路の断面データが破損しています。');
 const roadRanges=[['medianWidth',.3,60],['medianHeight',0,3],['walkHeight',0,2],['bankMax',0,45],['designSpeed',0,400],
  ['wallHeight',0,30],['wallThickness',0,20],['wallTextureLength',.05,500],['wallModelSpacing',.5,500],['wallModelTurn',-360,360],['centerLineWidth',.03,2],['taperLength',5,500],
  ...['bankAngle','bankStart','bankEnd'].map(key=>[key,-45,45])];
 if(w.roads.some(r=>r.medianType!=null&&!medianTypes.some(([key])=>key===r.medianType)||
  r.bankMode!=null&&!bankModes.some(([key])=>key===r.bankMode)||
  roadRanges.some(([key,min,max])=>r[key]!=null&&(!Number.isFinite(r[key])||r[key]<min||r[key]>max))||
  ['a','b'].some(end=>{
   const node=r[nodeSectionKey(end)];
   return node!=null&&(typeof node!=='object'||Array.isArray(node)||
    nodeSectionFields.some(([field,min,max])=>node[field]!=null&&(!Number.isFinite(node[field])||node[field]<min||node[field]>max||
     (field==='forward'||field==='backward')&&!Number.isInteger(node[field])))||roadSection(r,end==='a'?0:1).lanes<1);
  })||
  r.wallStyle!=null&&!roadWallStyles.some(([key])=>key===r.wallStyle)||
  r.wallModel!=null&&typeof r.wallModel!=='string'||
  ['walkLeft','walkRight','smoothJoin','wallLeft','wallRight','centerLineEnabled'].some(key=>r[key]!=null&&typeof r[key]!=='boolean')))throw Error('道路の断面データが破損しています。');
 if(!Array.isArray(w.objects)||w.objects.some(o=>!ok(o.p)||!Number.isFinite(o.rotation)||!(o.scale>0)||(!footprints[o.type]&&!Object.hasOwn(w.models,o.type))))throw Error('配置データが破損しています。');
 if(!Array.isArray(w.strokes)||w.strokes.some(s=>![s.x,s.z,s.radius,s.height,s.strength].every(Number.isFinite)||s.radius<=0||s.end!=null&&!ok(s.end))||!Array.isArray(w.paths)||w.paths.some(p=>!Array.isArray(p)||!p.every(ok)))throw Error('地形・経路データが破損しています。');
 w.groups??=[];w.junctions??={};w.tunnelRoofs??=[];w.contacts??=[];w.contactBindings??=[];
 w.nativeContacts??={};
 if(w.projectSetup!=null){
  const setup=w.projectSetup,ids=['mw','carbon','world','world-united','ug2','undercover','hpr','mw2012'];
  if(setup.schema!==1||!ids.includes(setup.targetGame)||!ids.includes(setup.baseWorld?.game)||
   typeof setup.baseWorld.file!=='string'||setup.baseWorld.locked!==true||
   JSON.stringify(setup.baseWorld.origin)!=='[0,0,0]')throw Error('基準ワールドの設定が不正です。');
 }
 if(w.omitSanJuan!=null&&typeof w.omitSanJuan!=='boolean')throw Error('サンフアン島の編集データが破損しています。');
 w.worldAssemblies??=[];
 if(!Array.isArray(w.worldAssemblies)||w.worldAssemblies.some(item=>!item||typeof item.id!=='string'||
  !['mw','ug2','carbon','undercover','world','world-united','hpr','mw2012'].includes(item.game)||typeof item.file!=='string'||!Number.isSafeInteger(item.bytes)||
  item.omitSanJuan!=null&&(item.game!=='world-united'||typeof item.omitSanJuan!=='boolean')||
  !ok(item.p)||item.pivot!=null&&!ok(item.pivot)||!Number.isFinite(item.rotation)||
  !(item.scale>0&&item.scale<=20)))throw Error('ワールドアセンブリのデータが破損しています。');
 if(typeof w.nativeContacts!=='object'||Array.isArray(w.nativeContacts)||Object.entries(w.nativeContacts).some(([id,face])=>
  !face||!/^[0-9a-f]{64}$/.test(face.bank)||!Number.isInteger(face.face)||face.face<0||face.face>0xffffffff||
  face.placement!=null&&(typeof face.placement!=='string'||face.placement.includes(':'))||
  face.surface!=null&&(typeof face.surface!=='string'||face.surface.length>80)||
  id!==(face.placement?'world:'+face.placement+':':'')+face.bank+':'+face.face||
  !['floor','wall'].includes(face.kind)||!Array.isArray(face.points)||face.points.length!==3||!face.points.every(ok)))
  throw Error('既設の接触判定の編集データが破損しています。');
 w.carpEdits??={};w.carpDrafts??=[];w.carpProfiles??={};w.carpTraffic??={};w.routePermissions??={};w.routePositions??={};
 const endpoint=value=>Number.isInteger(value)&&value>=0||ok(value);
 const flags=value=>Number.isInteger(value)&&value>=0&&value<=65535;
 if(!Array.isArray(w.carpDrafts)||w.carpDrafts.some(r=>!r||typeof r.id!=='string'||!endpoint(r.a)||!endpoint(r.b)||
  !ok(r.c1)||!ok(r.c2)||!flags(r.flags))||Object.values(w.carpEdits).some(r=>!r||
  r.flags!=null&&!flags(r.flags)||r.c1!=null&&!ok(r.c1)||r.c2!=null&&!ok(r.c2))||
  Object.values(w.routePermissions).some(value=>!Number.isInteger(value)||value<0||value>0xffffffff)||
  Object.values(w.routePositions).some(value=>!ok(value)))
  throw Error('CARPの編集データが破損しています。');
 const options=v=>v&&typeof v==='object'&&!Array.isArray(v),control=v=>v==null||['none','priority','stop','yield','signal'].includes(v);
 if(!options(w.junctions)||Object.values(w.junctions).some(j=>!options(j)||
  j.radius!=null&&(!Number.isFinite(j.radius)||j.radius<0||j.radius>24)||!control(j.control)||
  j.arms!=null&&(!options(j.arms)||Object.values(j.arms).some(a=>!options(a)||!control(a.control)))))
  throw Error('交差点の設定データが破損しています。');
 w.textures??={};w.groundMaterial??=null;w.meshPatches??=[];w.groundPatches??=[];
 if(w.modelClassifications!=null&&(!Array.isArray(w.modelClassifications)||w.modelClassifications.length>50000||
  w.modelClassifications.some(rule=>!rule||typeof (rule.Game??rule.game)!=='string'||
   typeof (rule.Name??rule.name)!=='string'||!(rule.Name??rule.name).length||
   !['terrain','roads','buildings','props','plants','signs','water','barrierWalls','backdrop','tunnelRoof'].includes(rule.Layer??rule.layer))))
  throw Error('モデル分類のデータが不正です。');
 if(!Array.isArray(w.groundPatches)||w.groundPatches.some(p=>typeof p.id!=='string'||!Number.isFinite(p.height)||
  (p.polygon!=null?(!Array.isArray(p.polygon)||p.polygon.length<3||p.polygon.length>1500||!p.polygon.every(x=>Array.isArray(x)&&x.length===2&&x.every(Number.isFinite))):(![p.x0,p.x1,p.z0,p.z1].every(Number.isFinite)||p.x1<=p.x0||p.z1<=p.z0))||
  p.matrix!=null&&(!Array.isArray(p.matrix)||p.matrix.length!==16||!p.matrix.every(Number.isFinite))||
  p.heights!=null&&(!Array.isArray(p.heights)||p.heights.length!==p.polygon?.length||!p.heights.every(Number.isFinite))||
  p.faces!=null&&(!Array.isArray(p.faces)||p.faces.length>5000||!p.faces.every(f=>Array.isArray(f)&&f.length===3&&f.every(i=>Number.isInteger(i)&&i>=0&&i<p.polygon?.length)))))throw Error('地面メッシュのデータが破損しています。');
 return w;
}
