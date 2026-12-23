import assert from 'node:assert/strict';
import {blank,node,road,roadSection,setRoadSection,split,roadHeading,roadPitch,rotateRoadNode,tiltRoadNode,setNodeBank,roadCenterLine,roadWalls,roadMedianType,setRoadNodeSection,validate,importFrs} from '../app/web/model.js';
import {roadNetwork,roadEdge,standaloneRoadRows,rowDimensions,roadExtentAt,laneBoundary} from '../app/web/road-layout.js';
import {connectCrossings,extendRoad,reverseRoad,requiredPoints,laidSegments,roadEndTangent} from '../app/web/road-tools.js';

const world=blank('Road network test','source');
const west=node(world,[-45,0,0]),east=node(world,[45,0,0]);
const south=node(world,[0,0,42]),highA=node(world,[23,8,-30]),highB=node(world,[23,8,29]);
const main=road(world,west,east,'street',[-28,0,0],[28,0,0]);
setRoadSection(main,0,{lanes:2,width:7});
setRoadSection(main,1,{lanes:6,width:21});
assert.equal(roadSection(main,.5).width,14);

const cross=node(world,[0,0,0]);
const branch=road(world,south,cross,'street',[2,0,16],[0,0,7]);
connectCrossings(world,[branch]);
assert.equal(world.roads.length,3);
assert.equal(roadSection(main,1).width,14);
const overpass=road(world,highA,highB,'street');
connectCrossings(world,[overpass]);
assert.equal(world.roads.length,4);

const connection=roadNetwork(world);
const joint=connection.joints.find(j=>j.id===cross);
assert.equal(joint.arms.length,3);
for(const {end,row,run} of joint.arms){
 const rows=connection.rows.get(run.road.id);
 const mouth=end==='a'?rows[0]:rows.at(-1);
 for(const side of [-1,1])
  assert.deepEqual(roadEdge(world,run.road,row,row.half*side),roadEdge(world,run.road,mouth,mouth.half*side));
}
const upper=roadSection(world.roads[2],0).width;
assert.equal(upper,14);
const previous=roadSection(main,.5).width;
split(world,main,.5);
assert.equal(roadSection(main,1).width,previous);
assert.equal(roadSection(world.roads.at(-1),0).width,previous);

console.log('Road profile split, T-junction mouths and grade separation passed');

const close=(a,b)=>assert.ok(Math.abs(a-b)<1e-6,`${a} != ${b}`);
const authored=blank('Median and node test','source');
const segment=road(authored,node(authored,[0,0,0]),node(authored,[80,0,0]),'avenue');
Object.assign(segment,{lanes:6,laneWidth:3.4,backward:2,medianType:'zebra',medianWidth:2,walkWidth:2,walkLeft:false,
 walkHeight:.22,bankMode:'fixed',bankAngle:12,materials:{zebra:{texture:'zebra',rotation:90},walkR:{texture:'brick',rotation:0}}});
const section=rowDimensions(segment,.5);
close(section.half,11.2);close(section.medianLeft,-4.4);
assert.deepEqual([section.walkLeft,section.walkRight,section.walkHeight],[0,2,.22]);
const stations=standaloneRoadRows(authored,segment),middle=stations[Math.floor(stations.length/2)];
assert.equal(stations[0].bank,0);assert.equal(stations.at(-1).bank,0);
close(middle.bank,Math.PI/15);
const right=roadEdge(authored,segment,middle,section.half),left=roadEdge(authored,segment,middle,-section.half);
close(right[1]-left[1],2*section.half*Math.sin(middle.bank));
const onGround={...authored,landscape:'plain'};
const clear=standaloneRoadRows(onGround,segment).find(row=>row.bankLift>0);
assert.ok(clear);
assert.ok(roadEdge(onGround,segment,clear,-roadExtentAt(clear,-1))[1]>=.03-1e-6);
setNodeBank(authored,segment,'b',7);
const extended=extendRoad(authored,segment,'b');
assert.deepEqual(authored.nodes[extended.b],[110,0,0]);
assert.equal(segment.b,extended.a);
assert.equal(extended.bankStart,7);
assert.notEqual(extended.materials.zebra,segment.materials.zebra);
const joined=roadNetwork(authored);
assert.equal(joined.joints.length,0);
const outgoing=joined.rows.get(segment.id).at(-1),incoming=joined.rows.get(extended.id)[0];
assert.deepEqual(roadEdge(authored,segment,outgoing,section.half),roadEdge(authored,extended,incoming,section.half));
setNodeBank(authored,segment,'b',-5);assert.equal(extended.bankStart,-5);
rotateRoadNode(authored,segment.b,Math.PI/6);
close(roadHeading(authored,segment,'b'),Math.PI/6);close(roadHeading(authored,extended,'a'),Math.PI/6);
const spoke=road(authored,segment.b,node(authored,[80,0,45]),'street');
delete segment.bankEnd;delete extended.bankStart;
const intersection=roadNetwork(authored).joints.find(j=>j.id===spoke.a);
assert.equal(intersection.arms.length,3);
for(const arm of intersection.arms){assert.equal(arm.row.medianScale,0);assert.equal(arm.row.bank,0);}
split(authored,segment,.35);
authored.roads.at(-1).materials.zebra.rotation=45;
assert.equal(segment.materials.zebra.rotation,90);
reverseRoad(extended);
assert.equal(extended.bankAngle,-12);assert.equal(extended.walkRight,false);assert.equal(extended.materials.walkL.texture,'brick');
const reloaded=validate(JSON.parse(JSON.stringify(authored)));
assert.equal(reloaded.roads[0].medianType,'zebra');
assert.throws(()=>validate({...reloaded,roads:[{...reloaded.roads[0],bankStart:46}]}));

const automatic=road(authored,node(authored,[0,0,90]),node(authored,[80,0,140]),'street',[35,0,90],[80,0,105]);
Object.assign(automatic,{bankMode:'auto',bankMax:9,designSpeed:95});
const autoRows=standaloneRoadRows(authored,automatic);
assert.ok(autoRows.every(row=>row.bank<=0&&row.bank>=-Math.PI/20));
assert.ok(autoRows.some(row=>row.bank<-.08));
reverseRoad(automatic);
assert.ok(standaloneRoadRows(authored,automatic).some(row=>row.bank>.08));

const frsProfile=Array(64).fill('0');
for(const [index,value] of Object.entries({0:'segment',1:3,2:1,3:2,4:3,5:2,6:3.4,10:1.8,11:.3,
 7:32,8:'ROAD_CENTRE',9:'ROAD_INNER',28:12,29:9,37:2,38:10,39:120,40:-8,41:4,42:2.5,43:.9,45:0,46:1,61:45}))frsProfile[index]=String(value);
const imported=validate(importFrs({entries:[],roads:[`FRSROADS 2\nnode 1 0 0 1 0 0\nnode 2 50 0 1 1 10\n${frsProfile.join(' ')}\nlanes 3 0 0 1 2 0 0 1 2\nwalkwidth 3 0 0 1 4\nstructure 3 1.25 0 0 0 0`]},'FRS road'));
const frsRoad=imported.roads[0];
assert.deepEqual([frsRoad.walkLeft,frsRoad.walkRight,frsRoad.walkHeight,frsRoad.medianType,frsRoad.medianWidth,frsRoad.medianHeight,
 frsRoad.bankMode,frsRoad.bankAngle],[false,true,.3,'barrier',2.5,.9,'fixed',-8]);
close(roadHeading(imported,frsRoad,'b'),Math.PI/18);
assert.equal(frsRoad.type,'avenue');assert.equal(frsRoad.taperLength,45);
assert.equal(frsRoad.frsTextureNames.centerLane,'ROAD_CENTRE');
assert.equal(frsRoad.wallThickness,1.25);
assert.equal(frsRoad.sections[0].lanes,4);assert.equal(frsRoad.sections[0].walkRight,4);
console.log('Median widths, sidewalk sides, auto and fixed banking, node rotation, extension, export geometry inputs and FRS profiles passed');

const chain=blank('Continuous curves','source'),positions=[[0,0,0],[42,0,0],[65,0,-29],[104,0,6]];
assert.equal(requiredPoints('continuous'),2);
let start={p:positions[0],id:node(chain,positions[0])};
const branches=[];
for(const p of positions.slice(1)){
 const [main,parallel]=laidSegments([start,{p}], 'continuous',32,14);
 const end=node(chain,p),leg=road(chain,start.id,end,'street',main.c1,main.c2);
 leg.smoothJoin=main.smoothJoin;
 if(branches.length)parallel.a.p.forEach((value,i)=>close(value,branches.at(-1).b.p[i]));
 branches.push(parallel);
 start={p,id:end,tangent:roadEndTangent(chain,leg,'b')};
}
const curved=roadNetwork(chain);
assert.equal(curved.joints.length,0);
for(const [a,b] of [[chain.roads[0],chain.roads[1]],[chain.roads[1],chain.roads[2]]]){
 const end=curved.rows.get(a.id).at(-1),start=curved.rows.get(b.id)[0];
 const left=roadEdge(chain,a,end,-end.half),right=roadEdge(chain,b,start,-start.half);
 left.forEach((value,i)=>close(value,right[i]));
}
console.log('Continuous curve and parallel join positions passed');

const grade=blank('Pitched node','source');
const startGrade=node(grade,[0,0,0]),middleGrade=node(grade,[30,0,0]),endGrade=node(grade,[70,0,0]);
const uphill=road(grade,startGrade,middleGrade),downstream=road(grade,middleGrade,endGrade);
uphill.groundProfile=[0,1,0];
const delta=.14-roadPitch(grade,uphill,'b'),initialDownstream=roadPitch(grade,downstream,'a');
assert.equal(tiltRoadNode(grade,uphill,'b',delta).length,2);
close(roadPitch(grade,uphill,'b'),.14);
close(roadPitch(grade,downstream,'a'),initialDownstream+delta);
close(roadHeading(grade,uphill,'b'),0);
assert.deepEqual(grade.nodes[middleGrade],[30,0,0]);
assert.equal(uphill.manualGrade,true);
assert.deepEqual(uphill.groundProfile,[0,1,0]);
Object.assign(uphill,{medianType:'zebra',centerLine:'dashed',materials:{centerLine:{texture:'yellowPaint'}},wallLeft:true,wallStyle:'guardrail'});
assert.equal(roadCenterLine(uphill),'dashed');
assert.deepEqual(roadWalls(uphill),{left:true,right:false,style:'guardrail',height:.8,spacing:4,turn:0});
reverseRoad(uphill);
assert.equal(roadWalls(uphill).right,true);
assert.equal(roadWalls(uphill).left,false);
console.log('Node pitch over a fitted grade and independent line and wall profiles passed');

const transition=blank('Six to four with an extended join','source');
const from=node(transition,[-120,0,0]),junction=node(transition,[0,0,0]),to=node(transition,[110,0,0]);
const wide=road(transition,from,junction,'avenue'),narrow=road(transition,junction,to,'avenue');
Object.assign(wide,{lanes:6,backward:3,laneWidth:4,taperLength:48,medianType:'zebra',medianWidth:4,
 walkWidth:3,walkHeight:.2,sideWidth:2,wallLeft:true,wallRight:true,wallHeight:2,bankEnd:6});
Object.assign(narrow,{lanes:4,backward:2,laneWidth:4,smoothJoin:true,medianType:'zebra',medianWidth:3,
 walkWidth:1,walkLeft:false,walkHeight:.1,sideWidth:.5,wallLeft:true,wallHeight:1,bankStart:2});
for(const reversed of [false,true]){
 const layout=roadNetwork(transition);
 assert.equal(layout.joints.length,0);
 const rows=layout.rows.get(wide.id),next=layout.rows.get(narrow.id);
 const at=distance=>rows.reduce((best,row)=>Math.abs(rows.at(-1).d-row.d-distance)<Math.abs(rows.at(-1).d-best.d-distance)?row:best);
 const previous=rows.at(-1),following=reversed?next.at(-1):next[0],sign=reversed?-1:1;
 assert.deepEqual(at(55).forwardSlots,[4,4,4]);
 assert.deepEqual(at(55).backSlots,[4,4,4]);
 for(const side of ['backSlots','forwardSlots']){
  assert.deepEqual(at(24)[side].slice(0,2),[4,4]);
  assert.ok(at(24)[side][2]>1.8&&at(24)[side][2]<2.2);
  assert.deepEqual(previous[side],[4,4,0]);
 }
 close(previous.textureD,following.textureD);
 close(previous.median,3);
 close(previous.side,.5);
 close(previous.walkLeft,0);
 close(previous.walkRight,1);
 close(previous.wallHeightL,1);
 close(previous.wallHeightR,0);
 close(previous.bank,following.bank*sign);
 assert.ok(at(24).median>3&&at(24).median<4&&at(24).walkLeft>0&&at(24).walkLeft<3);
 for(const side of [-1,1]){
  roadEdge(transition,wide,previous,side*roadExtentAt(previous,side)).forEach((value,i)=>
   close(value,roadEdge(transition,narrow,following,side*sign*roadExtentAt(following,side*sign))[i]));
  close(laneBoundary(previous,side,1),laneBoundary(following,side*sign,1)*sign);
 }
 reverseRoad(narrow);
}
setRoadSection(narrow,0,{lanes:4,width:16,backward:1,walkLeft:0,shift:-2,clearance:4});
setRoadSection(narrow,1,{lanes:6,width:24,backward:3,walkLeft:4,shift:2,clearance:8});
const midpointProfile=rowDimensions(narrow,.5);
assert.deepEqual(midpointProfile.backSlots,[4,2,2]);assert.deepEqual(midpointProfile.forwardSlots,[4,4,4]);
assert.deepEqual([midpointProfile.walkLeft,midpointProfile.shift,midpointProfile.clearance],[2,0,6]);
assert.deepEqual([rowDimensions(narrow,.25).shift,rowDimensions(narrow,.75).shift],[-1.375,1.375]);
validate(JSON.parse(JSON.stringify(transition)));
console.log('Six to four taper, reversed joins, bank and texture phase, side paths and walls, per-section direction, shift and clearance passed');

const nodesTest=blank('Node-scoped taper','source');
const ids=[0,80,160,240].map(x=>node(nodesTest,[x,0,0]));
const segments=ids.slice(1).map((id,i)=>road(nodesTest,ids[i],id,'avenue'));
const [lead,taperRoad,tail]=segments;
for(const s of segments)Object.assign(s,{lanes:6,laneWidth:4,backward:3,walkWidth:0});
assert.ok(setRoadNodeSection(nodesTest,taperRoad,'b',{forward:2,backward:2,median:4,walk:3,clearance:7}));
assert.ok(setRoadNodeSection(nodesTest,tail,'b',{forward:2,backward:2,median:4,walk:3,clearance:7}));
assert.equal(roadMedianType(taperRoad),'zebra');
assert.deepEqual(segments.map(s=>s.lanes),[6,6,6]);
assert.deepEqual(segments.map(s=>roadSection(s,.5).lanes),[6,5,4]);
assert.deepEqual(segments.map(s=>roadSection(s,.5).walkLeft),[0,1.5,3]);
assert.equal(roadSection(taperRoad,1).width,16);
assert.equal(roadSection(taperRoad,0).median,0);
assert.equal(roadSection(taperRoad,1).clearance,7);
assert.ok(setRoadNodeSection(nodesTest,taperRoad,'b',{width:23}));
assert.equal(roadSection(taperRoad,1).width,19);
assert.equal(roadSection(tail,0).width,19);
assert.equal(roadSection(taperRoad,0).width,24);
const changed=roadNetwork(nodesTest);
assert.equal(changed.joints.length,0);
assert.deepEqual(changed.rows.get(lead.id)[0].backSlots,[4,4,4]);
assert.equal(changed.rows.get(taperRoad.id).at(-1).median,4);
assert.ok(setRoadNodeSection(nodesTest,taperRoad,'b',{width:null}));
assert.equal(roadSection(taperRoad,1).width,16);
assert.equal(roadSection(taperRoad,1).median,4);
assert.equal(setRoadNodeSection(nodesTest,taperRoad,'b',{forward:0,backward:0}),false);
const branchRoad=road(nodesTest,ids[2],node(nodesTest,[160,0,100]),'street');
assert.ok(setRoadNodeSection(nodesTest,branchRoad,'a',{width:12,walk:2}));
assert.equal(roadSection(branchRoad,0).width,12);
assert.equal(roadSection(taperRoad,1).width,16);
assert.equal(roadSection(tail,0).width,16);
const nodeExtended=extendRoad(nodesTest,tail,'b');
assert.equal(roadSection(nodeExtended,0).lanes,4);
assert.equal(roadSection(nodeExtended,1).lanes,6);
assert.equal(nodeExtended.lanes,6);
const second=split(nodesTest,taperRoad,.5);
const splitTail=nodesTest.roads.find(r=>r.a===second);
assert.equal(roadSection(splitTail,0).lanes,5);
assert.equal(roadSection(splitTail,1).lanes,4);
validate(JSON.parse(JSON.stringify(nodesTest)));
console.log('FRS node-scoped taper, shared endpoint, median and sidewalk, endpoint-only extension, branch scope and override reset passed');

for(const structure of ['boxTunnel','bridge','slabRoad']){
 const w=blank('Structural transition','source');
 const a=node(w,[-82,0,0]),b=node(w,[0,1,0]),c=node(w,[58,4,1.2]);
 const approach=road(w,a,b,'street'),deck=road(w,c,b,structure);
 Object.assign(approach,{lanes:4,backward:2,laneWidth:4,walkWidth:0,sideWidth:2,materials:{
  road:{texture:'game-road',tileAlong:93.044},sideL:{texture:'game-shoulder',tileAlong:92.873}}});
 Object.assign(deck,{lanes:4,backward:2,laneWidth:3.5,walkWidth:1.3,sideWidth:.5,materials:{
  road:{texture:'game-road',tileAlong:91.778},sideR:{texture:'game-shoulder',tileAlong:91.1}}});
 const result=roadNetwork(w),first=result.rows.get(approach.id).at(-1),last=result.rows.get(deck.id).at(-1);
 assert.equal(result.joints.length,0);
 close(first.textureCycles.road,last.textureCycles.road);
 close(first.textureCycles.sideL,last.textureCycles.sideR);
 assert.equal(last.tunnelContinues,false);
 assert.equal(last.bridgeContinues,false);
 for(const side of [-1,1]){
  roadEdge(w,approach,first,side*roadExtentAt(first,side)).forEach((value,i)=>
   close(value,roadEdge(w,deck,last,-side*roadExtentAt(last,-side))[i]));
 }
}
console.log('Road-to-tunnel and road-to-bridge seams share cross-sections and texture phase, even across reversed sections and different repeats');
