import * as T from 'three';
import {terrainAt,profiles,roadMarkings,roadWalls,roadMedianType,mix} from './model.js';
import {finishFor,surfaceMaterial,roadRibbonUV,roadSurfaceUV,remapUV,lanePaintOptions,nativeRoadPaint} from './materials.js';
import {assetMesh} from './assets.js';
import {roadEdge,roadFinish,standaloneRoadRows,tunnelSection,walkWidthAt,roadExtentAt,laneBoundary,laneSlots} from './road-layout.js';

export function roadMesh(world,road,ghost=false,rows=standaloneRoadRows(world,road),groundAt=null,models=null){
 const category=profiles[road.type]??profiles.street,structure=category[3],finish=roadFinish(road,category);
 const ribbons=new Map(),steps=rows.length-1,length=rows.at(-1).d-rows[0].d;
 const model=new T.Group();
 model.name='Road_'+road.id;
 model.userData={kind:'road',id:road.id,layer:'roads'};
 const edge=(row,n,height)=>roadEdge(world,road,row,n,height);
 function addFaces(ends,slot,color=null,vertical=false,contact=null,facing=null){
  const key=color??(slot+'_'+(contact??''));
  const surface=slot==='tunnelRoof'?'tunnel':slot.startsWith('centerLane')?'centerLane':slot;
  if(!ribbons.has(key))ribbons.set(key,{coords:[],uv:[],config:color?null:finishFor(world,road,surface),color,slot,surface,contact});
  const batch=ribbons.get(key), config=batch.config;
  for(let i=0;i<ends.length;i+=3){
   const tri=ends.slice(i,i+3),points=tri.map(([row,offset,high,,extrusion=0])=>{
    const point=edge(row,offset,high);
    return [point[0]+row.nx*extrusion,point[1],point[2]+row.nz*extrusion];
   });
   const [p,q,r]=points,u=q.map((n,k)=>n-p[k]),v=r.map((n,k)=>n-p[k]);
   const normal=[u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]];
   if(Math.hypot(...normal)<1e-7)continue;
   if(facing&&normal.reduce((dot,n,i)=>dot+n*facing[i],0)<0){
    [points[1],points[2]]=[points[2],points[1]];
    [tri[1],tri[2]]=[tri[2],tri[1]];
   }
   batch.coords.push(...points.flat());
   if(config)for(const [row,offset,high,ribbonPosition] of tri)
    batch.uv.push(...(slot==='road'&&!ribbonPosition?roadSurfaceUV(config,row,offset,row.d,road):roadRibbonUV(config,row,slot,offset,high,vertical,ribbonPosition)));
  }
 }
 function strip(a,b,l,r,slot,lower=0,upper=lower,color=null,contact=null,uv=null){
  const at=(offset,row)=>typeof offset==='function'?offset(row):offset;
  const al=[a,at(l,a),at(lower,a)],ar=[a,at(r,a),at(upper,a)];
  const bl=[b,at(l,b),at(lower,b)],br=[b,at(r,b),at(upper,b)];
  if(uv)for(const [left,right] of [[al,ar],[bl,br]]){
   const span=Math.hypot(right[1]-left[1],right[2]-left[2]);
   left.push(uv[2]==null?[uv[0]*span,span,uv[3],0,uv[4],uv[5],uv[0]]:[uv[0],uv[2]]);
   right.push(uv[2]==null?[uv[1]*span,span,uv[3],0,uv[4],uv[5],uv[1]]:[uv[1],uv[2]]);
  }
  addFaces([al,ar,bl,bl,ar,br],slot,color,al[1]===ar[1]&&bl[1]===br[1],contact);
 }
 const boundary=(sign,key,delta=0)=>row=>sign*row[key]+delta;
 const walkEdge=sign=>row=>sign*(row.half+walkWidthAt(row,sign));
 const outerEdge=(sign,delta=0)=>row=>sign*roadExtentAt(row,sign)+delta;
 const medianType=roadMedianType(road);
 const medianLeft=row=>row.medianLeft,medianRight=row=>row.medianLeft+row.median;
 const medianHeight=row=>row.medianHeight*row.medianScale;
 const slopeInset=row=>medianType==='barrier'?(row.median-Math.min(.3,row.median*.5))*.5*row.medianScale:0;
 const topLeft=row=>medianLeft(row)+slopeInset(row),topRight=row=>medianRight(row)-slopeInset(row);
 const walls=roadWalls(road),plainWall=[0,1],paint=lanePaintOptions(world,road),marking=paint.marking,lanePaint=roadMarkings(road);
 const bakedShoulder=sign=>nativeRoadPaint(world,finishFor(world,road,sign<0?'sideL':'sideR').texture)==='shoulder';
 const thickness=road.wallThickness??0;
 function wallShell(a,b,side,slot,offset,bottom,top,tunnel=false){
  const facing=[side*(a.nx+b.nx),0,side*(a.nz+b.nz)];
  const invert=direction=>direction.map(n=>-n);
  const span=row=>Math.max(.01,top(row)-bottom(row));
  const textureSpan=row=>tunnel?8:span(row);
  const vertex=(row,y,u,outer,travel=0)=>[row,offset(row),y,[u,textureSpan(row),0,travel],outer?side*thickness:0];
  const panel=(vertices,normal,contact='wall')=>{
   const [a,b,c,d]=vertices;
   addFaces([a,b,d,d,b,c],slot,null,true,contact,normal);
  };
  const low=(row,outer)=>vertex(row,bottom(row),0,outer);
  const high=(row,outer)=>vertex(row,top(row),span(row),outer);
  panel([low(a,false),high(a,false),high(b,false),low(b,false)],invert(facing));
  if(!thickness)return;
  panel([low(a,true),high(a,true),high(b,true),low(b,true)],facing);
  for(const [height,normal] of [[top,[0,1,0]],[bottom,[0,-1,0]]])
   panel([vertex(a,height(a),0,false),vertex(a,height(a),thickness,true),
    vertex(b,height(b),thickness,true),vertex(b,height(b),0,false)],normal,'ground');
  for(const [row,sign] of [[a,-1],[b,1]])if(row.wallCaps?.[side>0?1:0]&&top(row)-bottom(row)>1e-5)
   panel([low(row,false),high(row,false),vertex(row,top(row),span(row),true,thickness),
    vertex(row,bottom(row),0,true,thickness)],[sign*row.nz,0,-sign*row.nx]);
 }
 const wallHeight=(row,sign)=>sign<0?row.wallHeightL:row.wallHeightR;
 const shoulderHeight=sign=>bakedShoulder(sign)?0:.04;
 const wallBase=sign=>row=>{
  const curb=row.walkHeight*Math.min(1,walkWidthAt(row,sign)*5),shoulder=Math.min(1,row.side*5);
  return curb+(shoulderHeight(sign)-curb)*shoulder;
 };
 const guardProfile=[[0,.42],[.07,.5],[.02,.6],[.07,.7],[0,.8]];
 const tunnel=structure==='tunnel'?tunnelSection(road.type):null;
 const tunnelCrown=tunnel&&Math.max(...tunnel.map(([,height])=>height));
 const cover=tunnel&&groundAt?new Map(rows.map(row=>{
  const ground=groundAt(...row.p);return [row,ground===null?null:Math.max(0,ground-row.p[1]-.17)];
 })):null;
 const roof=(a,b)=>!cover||cover.get(a)===null||cover.get(b)===null||(cover.get(a)+cover.get(b))/2>=2.35;
 const portals=[];
 const slab=road.type==='slabRoad'?1.1:.75;
 for(let i=1;i<rows.length;i++){
  const a=rows[i-1],b=rows[i];
  if(structure==='fence'){
   const high=road.wallHeight??1.8;
   if(road.type==='masonryWall'){
    for(const sign of [-1,1])strip(a,b,boundary(sign,'half'),boundary(sign,'half'),'wall',0,high);
    strip(a,b,boundary(-1,'half'),boundary(1,'half'),'wall',high);
   }else{
    const bands=road.type==='railFence'?[.26,.56,.86]:[.08,.18,.28,.38,.48,.58,.68,.78,.88,.98];
    for(const factor of bands)strip(a,b,0,0,'line',high*factor,high*factor+.035,road.tint??'#647778');
    if(i===1||i===rows.length-1||Math.floor(a.d/2.6)!==Math.floor(b.d/2.6)){
     const end={...a,p:a.p.map((v,k)=>v+(b.p[k]-v)*.05)};
     const offset=(road.facing??1)*a.half;
     strip(a,end,offset,offset,'line',0,high,road.tint??'#647778');
    }
   }
   continue;
  }
  for(const sign of [-1,1]){
   const slots=Math.max(laneSlots(a,sign).length,laneSlots(b,sign).length),left=sign<0;
   for(let j=0;j<slots;j++){
    const inner=row=>laneBoundary(row,sign,j),outer=row=>laneBoundary(row,sign,j+1);
    const center=j===0&&paint.centerSlot,slot=center?(left?'centerLaneL':'centerLaneR'):'road';
    const uv=[+(left),+(!left),null,sign,center?paint.nativeCenter:paint.nativeRoad,center&&paint.cropCenter];
    strip(a,b,left?outer:inner,left?inner:outer,slot,0,0,null,null,uv);
   }
  }
  if(a.median>0||b.median>0){
   if(!a.medianScale&&!b.medianScale)strip(a,b,medianLeft,medianRight,'road');
   else if(medianType==='zebra')strip(a,b,medianLeft,medianRight,a.medianScale<1||b.medianScale<1?'road':'zebra');
   else{
    const barrier=medianType==='barrier';
    strip(a,b,medianLeft,topLeft,'median',0,medianHeight,null,barrier?null:'wall');
    strip(a,b,topLeft,topRight,'median',medianHeight,medianHeight,null,barrier?null:'ground');
    strip(a,b,topRight,medianRight,'median',medianHeight,0,null,barrier?null:'wall');
    if(barrier&&!ghost){
     strip(a,b,medianLeft,medianLeft,'medianBarrier',0,medianHeight,null,'wall');
     strip(a,b,medianRight,medianRight,'medianBarrier',medianHeight,0,null,'wall');
    }
    for(const row of [a,b])if(row.medianCap&&medianHeight(row)>0){
     const al=[row,medianLeft(row),0],ar=[row,medianRight(row),0];
     const bl=[row,topLeft(row),medianHeight(row)],br=[row,topRight(row),medianHeight(row)];
     addFaces(row===a?[al,ar,bl,ar,br,bl]:[al,bl,ar,ar,bl,br],'median',null,false,'wall');
    }
   }
  }
  for(const sign of [-1,1]){
   const suffix=sign===-1?'L':'R';
   if(walkWidthAt(a,sign)>0||walkWidthAt(b,sign)>0){
    const height=row=>row.walkHeight;
    const u=sign*(a.textureDirection??1)<0?[1,0]:[0,1];
    strip(a,b,boundary(sign,'half'),walkEdge(sign),'walk'+suffix,height,height,null,null,u);
    strip(a,b,boundary(sign,'half'),boundary(sign,'half'),'walk'+suffix,0,height);
   }
   if(a.side>0||b.side>0){
    const baked=bakedShoulder(sign);
    const uv=!baked&&sign*(a.textureDirection??1)<0?[1,0]:[0,1];
    strip(a,b,walkEdge(sign),outerEdge(sign),'side'+suffix,shoulderHeight(sign),shoulderHeight(sign),null,null,[...uv,null,0,baked]);
   }
   if(!tunnel&&(wallHeight(a,sign)>0||wallHeight(b,sign)>0)){
    const slot='wall'+suffix,base=wallBase(sign),top=row=>base(row)+wallHeight(row,sign);
    if(walls.style==='flat')wallShell(a,b,sign,slot,outerEdge(sign),base,top);
    else if(ghost&&walls.style==='model')strip(a,b,outerEdge(sign),outerEdge(sign),slot,base,top,null,'wall',plainWall);
    else{
     if(!ghost)strip(a,b,outerEdge(sign),outerEdge(sign),'roadsideCollision',row=>base(row)-Math.min(.5,wallHeight(row,sign)),
      row=>base(row)+(walls.style==='collision'?wallHeight(row,sign):Math.min(3,wallHeight(row,sign)*3/.8)),'#888888','wall');
     if(walls.style==='guardrail'){
      for(let j=1;j<guardProfile.length;j++){
       const [l,h]=guardProfile[j-1],[r,k]=guardProfile[j];
       const level=value=>row=>base(row)+value*wallHeight(row,sign)/.8;
       const offset=value=>row=>outerEdge(sign)(row)-sign*value*wallHeight(row,sign)/.8;
       strip(a,b,offset(l),offset(r),slot,level(h),level(k),null,false,[(h-.42)/.38,(k-.42)/.38,1]);
      }
     }
    }
   }
   if(structure==='bridge')strip(a,b,outerEdge(sign),outerEdge(sign),'bridge',.05,-slab);
   if(lanePaint&&!bakedShoulder(sign))strip(a,b,boundary(sign,'half',-sign*.23-.068),boundary(sign,'half',-sign*.23+.068),'line',.034,.034,'#e6e3d7');
   if(finish==='parking'&&Math.floor(a.d/5)!==Math.floor(b.d/5)){
    const slanted=road.type==='parkingAngle'||road.type.startsWith('park-')&&road.type.endsWith('-1');
    if(slanted)strip(a,b,walkEdge(sign),outerEdge(sign),'line',.07,.07,'#e6e3d7');
    else{
     const mark={...a,p:a.p.map((v,k)=>v+(b.p[k]-v)*.09),d:a.d+.15};
     strip(a,mark,walkEdge(sign),outerEdge(sign),'line',.07,.07,'#e6e3d7');
    }
   }
   if(finish==='bus'||finish==='bike')
    strip(a,b,row=>walkEdge(sign)(row)+sign*.14,outerEdge(sign,-sign*.15),'line',.055,.055,finish==='bus'?'#9d5546':'#548c70');
  }
  if(structure==='bridge'){
   strip(a,b,outerEdge(-1),outerEdge(1),'bridge',-slab);
   for(const [row,end] of [[a,i===1],[b,i===steps]])if(end&&!row.bridgeContinues){
    const left=outerEdge(-1)(row),right=outerEdge(1)(row);
    const al=[row,left,0],ar=[row,right,0],bl=[row,left,-slab],br=[row,right,-slab];
    addFaces(row===a?[al,ar,bl,bl,ar,br]:[al,bl,ar,ar,bl,br],'bridge',null,true);
   }
  }
  if(tunnel){
   if(roof(a,b)){
    if(i===1?!a.tunnelContinues:!roof(rows[i-2],a))portals.push(a);
    if(i===steps?!b.tunnelContinues:!roof(b,rows[i+1]))portals.push(b);
    for(let j=1;j<tunnel.length;j++){
     const [l,h]=tunnel[j-1],[r,k]=tunnel[j];
     const roof=l!==r&&Math.min(h,k)>=2&&Math.abs(r-l)*Math.min(a.extent,b.extent)>=Math.abs(k-h);
     const low=row=>Math.min(h,k)*row.clearance/tunnelCrown,high=row=>Math.max(h,k)*row.clearance/tunnelCrown;
     if(l===r){
      const side=Math.sign(l),offset=row=>row.extent*l;
      if(walls.style==='collision')strip(a,b,offset,offset,'roadsideCollision',low,high,'#888888','wall');
      else wallShell(a,b,side,side<0?'wallL':'wallR',offset,low,high,true);
     }else strip(a,b,row=>row.extent*l,row=>row.extent*r,roof?'tunnelRoof':'tunnel',
      row=>h*row.clearance/tunnelCrown,row=>k*row.clearance/tunnelCrown);
    }
   }else if((cover.get(a)??0)>.06||(cover.get(b)??0)>.06){
    for(const sign of [-1,1])strip(a,b,boundary(sign,'extent'),boundary(sign,'extent'),'wall',0,row=>(cover.get(row)??0)+.10);
   }
  }
  if(finish==='tram')for(const lane of [-1,1])for(const rail of [-.63,.63]){
   const x=row=>lane*row.half/2+rail;strip(a,b,row=>x(row)-.042,row=>x(row)+.042,'line',.045,.045,'#9e9693');
  }
  const dashed=Math.floor((a.textureD??a.d)/4)%2===0;
  if(marking!=='none'&&(a.median||a.back>.02&&a.lanes-a.back>.02)&&(marking!=='dashed'||dashed)){
   const half=(road.centerLineWidth??(marking==='double'?.126:.166))/2;
   const center=x=>strip(a,b,row=>x(row)-half,row=>x(row)+half,'centerLine',.042,.042,null,null,plainWall);
   if(a.median){center(row=>medianLeft(row)-half);center(row=>medianRight(row)+half);}
   else if(marking==='double')for(const sign of [-1,1])center(row=>medianLeft(row)+sign*(half+.1));
   else center(medianLeft);
  }
  if(lanePaint&&!paint.nativeRoad&&dashed)for(const sign of [-1,1]){
   for(let lane=1;lane<Math.max(laneSlots(a,sign).length,laneSlots(b,sign).length);lane++){
    const width=row=>Math.min(.07,(laneSlots(row,sign)[lane]??0)*.2,(laneSlots(row,sign)[lane-1]??0)*.2);
    if(width(a)+width(b)<.001)continue;
    const x=row=>laneBoundary(row,sign,lane);
    strip(a,b,row=>x(row)-width(row),row=>x(row)+width(row),'line',.04,.04,'#e6e3d7');
   }
  }
 }
 const previewMat=ghost?new T.MeshBasicMaterial({color:'#66dcf5',transparent:true,opacity:.54,depthWrite:false,side:T.DoubleSide}):null;
 for(const {coords,uv,color,slot,surface,config,contact} of ribbons.values()){
  if(!coords.length)continue;
  const geom=new T.BufferGeometry();geom.setAttribute('position',new T.Float32BufferAttribute(coords,3));geom.computeVertexNormals();
  if(config)geom.setAttribute('uv',new T.Float32BufferAttribute(uv,2));
  const material=previewMat??(color?new T.MeshBasicMaterial({color,side:T.DoubleSide}):surfaceMaterial(world,road,surface));
  const mesh=new T.Mesh(geom,material);
  mesh.receiveShadow=true;
  mesh.userData={slot:surface==='centerLane'?surface:slot,contact,ownMaterial:ghost?model.children.length===0:Boolean(color)};
  if(slot==='medianBarrier'||slot==='roadsideCollision'){mesh.visible=false;mesh.userData.zlCollisionOnly=true;}
  if(slot==='tunnelRoof')mesh.userData.layer='tunnelRoof';
  model.add(mesh);
 }
 if(!ghost&&!tunnel&&structure!=='fence'&&['guardrail','model'].includes(walls.style)){
  const rail=walls.style==='guardrail',step=rail?2:walls.spacing;
  const template=!rail&&models?.get(road.wallModel),offset=template?new T.Box3().setFromObject(template).min.y:0;
  for(const sign of [-1,1]){
   if(!rows.some(row=>wallHeight(row,sign)>0))continue;
   const slot=sign<0?'wallL':'wallR',placingMaterial=surfaceMaterial(world,road,slot);
   const replaceModelMaterial=road.materials?.[slot]||road.materials?.wall;
   const first=rows[0],relative=(step/2-(first.textureD??first.d))*(first.textureDirection??1);
   let i=1;
   for(let d=first.d+((relative%step)+step)%step;d<rows.at(-1).d;d+=step){
    while(rows[i].d<d)i++;
    const a=rows[i-1],b=rows[i],f=(d-a.d)/(b.d-a.d),base=wallBase(sign);
    const height=wallHeight(a,sign)+(wallHeight(b,sign)-wallHeight(a,sign))*f;
    if(height<.05)continue;
    const position=mix(edge(a,outerEdge(sign)(a),base(a)),edge(b,outerEdge(sign)(b),base(b)),f);
    const yaw=Math.atan2(a.nx+(b.nx-a.nx)*f,a.nz+(b.nz-a.nz)*f);
    const width=height*.15;
    const object=rail?new T.Mesh(new T.BoxGeometry(width,height*.975,width),placingMaterial):template?.clone()??assetMesh(road.wallModel==='masonryWall'?'masonryWall':'barrier');
    if(!rail)object.scale.y*=height/Math.max(.01,walls.height);
    object.position.set(position[0],position[1]+(rail?height*.4875:-offset*object.scale.y),position[2]);
    object.rotation.y=yaw+(rail?0:walls.turn*Math.PI/180+(sign<0?Math.PI:0));
    object.traverse(part=>{if(!part.isMesh)return;
     part.userData={...part.userData,slot,contact:false,shared:!rail};
     if(replaceModelMaterial)part.material=placingMaterial;
    });
    model.add(object);
   }
  }
 }
 if(!ghost&&structure==='bridge'){
  const material=surfaceMaterial(world,road,'bridge');
  const pierMaterial=surfaceMaterial(world,road,'bridgePillar'),pierFinish=finishFor(world,road,'bridgePillar');
  let nextPier=rows[0].d+12;
  for(const [i,row] of rows.entries()){
   const end=i===0||i===rows.length-1;
   if(row.fixedSeam||!end&&row.d<nextPier)continue;
   if(!end)nextPier=row.d+22;
   const ground=groundAt?.(...row.p)??(world.landscape==='source'?null:terrainAt(world,row.p[0],row.p[2]));
   if(ground===null)continue;
   const height=row.p[1]+.17-slab-ground;
   if(height<.28)continue;
   const geometry=new T.BoxGeometry(end?row.extent*2:road.type==='suspension'?2.4:row.half*1.18,height,end?2.5:1.7);
   const uv=geometry.attributes.uv;
   for(let j=0;j<uv.count;j++)uv.setXY(j,...remapUV(uv.getX(j),uv.getY(j),pierFinish));
   const pier=new T.Mesh(geometry,pierMaterial);
   pier.position.set(row.p[0],ground+height/2,row.p[2]);
   pier.rotation.y=Math.atan2(row.nx,row.nz)+Math.PI/2;
   pier.userData.slot='bridgePillar';model.add(pier);
  }
  if(road.type==='archbridge'||road.type==='suspension'){
   const arch=road.type==='archbridge', height=Math.min(34,Math.max(6,length*(arch?.15:.22)));
   for(const sign of [-1,1]){
    const points=rows.map((row,i)=>{
     const t=i/(rows.length-1),dy=arch?-height*Math.sin(Math.PI*t):height*(.12+.88*Math.pow(2*t-1,2));
     return new T.Vector3(...edge(row,sign*row.extent,dy));
    });
    if(length>8){
     const line=new T.Mesh(new T.TubeGeometry(new T.CatmullRomCurve3(points),Math.min(128,steps*2),arch?.38:.17,5,false),material);
     line.userData.slot='bridge';model.add(line);
    }
    for(let i=0;i<rows.length;i+=Math.max(4,Math.floor(steps/12))){
     const lower=new T.Vector3(...edge(rows[i],sign*rows[i].extent,0)),upper=points[i];
     const vector=upper.clone().sub(lower);
     if(vector.length()<.1)continue;
     const support=new T.Mesh(new T.CylinderGeometry(arch?.18:.065,arch?.18:.065,vector.length(),6),material);
     support.position.copy(lower).addScaledVector(vector,.5);
     support.quaternion.setFromUnitVectors(new T.Vector3(0,1,0),vector.normalize());
     support.userData.slot='bridge';model.add(support);
    }
   }
  }
 }
 if(tunnel){
  for(const row of portals){
   const coords=[];
   const outer=([n,h])=>edge(row,n*row.extent+Math.sign(n)*.55,h*row.clearance/tunnelCrown+(h>.1?.55:0));
   const inner=([n,h])=>edge(row,n*row.extent,h*row.clearance/tunnelCrown);
   for(let i=1;i<tunnel.length;i++){
    const a=tunnel[i-1],b=tunnel[i];coords.push(...inner(a),...outer(a),...inner(b),...inner(b),...outer(a),...outer(b));
   }
   const g=new T.BufferGeometry();g.setAttribute('position',new T.Float32BufferAttribute(coords,3));
   g.setAttribute('uv',new T.Float32BufferAttribute(coords.flatMap((v,i)=>i%3===0?[v*.2,coords[i+1]*.2]:[]),2));g.computeVertexNormals();
   const frame=new T.Mesh(g,previewMat??surfaceMaterial(world,road,'wall'));frame.userData.slot='wall';model.add(frame);
  }
 }
 if(!ghost&&(finish==='trees'||road.plants)){
  const config=road.plants??{type:'oak',spacing:12,size:.66,sides:'both'};
  const sides=({left:[-1],right:[1],median:[0]})[config.sides]??[-1,1];
  let next=config.spacing/2;
  for(const row of rows){
   if(row.d<next)continue;
   next+=config.spacing;
   for(const sign of sides){
    if(!sign&&row.median&&(!row.medianScale||medianType==='barrier'||medianType==='zebra'))continue;
    const offset=sign?sign*(roadExtentAt(row,sign)+1.5):row.median?row.medianLeft+row.median/2:0;
    const tree=assetMesh(config.type);
    tree.position.fromArray(edge(row,offset,!sign&&row.median?medianHeight(row):.04));tree.castShadow=true;
    tree.scale.setScalar(config.size);tree.userData={slot:'ground',layer:'plants',shared:true};model.add(tree);
   }
  }
 }
 return model;
}
