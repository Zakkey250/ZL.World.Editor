import * as T from 'three';

const axes=[new T.Vector3(1,0,0),new T.Vector3(0,1,0),new T.Vector3(0,0,1)];
const colors=['#ff8177','#95e489','#83c0ff'];
const labels=['X','Y','Z'];
const xy=e=>[e.clientX,e.clientY];
const dot=(a,b)=>a[0]*b[0]+a[1]*b[1];
const minus=(a,b)=>[a[0]-b[0],a[1]-b[1]];
function segmentDistance(p,a,b){
 const d=minus(b,a),v=minus(p,a),t=T.MathUtils.clamp(dot(v,d)/(dot(d,d)||1),0,1);
 return Math.hypot(v[0]-d[0]*t,v[1]-d[1]*t);
}
export class Gizmo {
 constructor(canvas,view){this.canvas=canvas;this.view=view;this.targets=[];}
 draw(pivot,mode,anchors=[],active=null,roadForward=null){
  const {canvas,view}=this,ratio=Math.min(devicePixelRatio,2);
  const w=Math.round(canvas.clientWidth*ratio),h=Math.round(canvas.clientHeight*ratio);
  if(canvas.width!==w||canvas.height!==h){canvas.width=w;canvas.height=h;}
  const ctx=canvas.getContext('2d');
  ctx.setTransform(ratio,0,0,ratio,0,0);ctx.clearRect(0,0,w/ratio,h/ratio);
  this.targets=[];
  const line=(a,b,color,weight=2)=>{
   ctx.beginPath();ctx.moveTo(...a);ctx.lineTo(...b);ctx.strokeStyle='#171f25';ctx.lineWidth=weight+2.3;ctx.stroke();
   ctx.strokeStyle=color;ctx.lineWidth=weight;ctx.stroke();
  };
  const knob=(p,color,mark,radius)=>{
   ctx.beginPath();ctx.arc(...p,radius,0,Math.PI*2);ctx.fillStyle='#182326';ctx.fill();
   ctx.lineWidth=2;ctx.strokeStyle=color;ctx.stroke();
   ctx.font='bold 10px Segoe UI';ctx.textAlign='center';ctx.textBaseline='middle';ctx.fillStyle=color;
   if(mark)ctx.fillText(mark,p[0],p[1]+.5);
  };
  for(const {key,p,label} of anchors){
   if(key===active)continue;
   const screen=view.project(p);
   knob(screen,'#f7d797',label,8);this.targets.push({kind:'anchor',key,point:screen});
  }
  if(!pivot)return;
  const center=new T.Vector3(...pivot),origin=view.project(pivot);
  const camera=view.camera;
  if(new T.Vector3(...pivot).project(camera).z>1)return;
  const meters=view.camera.isPerspectiveCamera?
   -center.clone().applyMatrix4(camera.matrixWorldInverse).z*2*Math.tan(T.MathUtils.degToRad(camera.fov/2))/canvas.clientHeight:
   view.span/canvas.clientHeight;
  if(!(meters>0))return;
  if(mode==='move'){
   knob(origin,'#edf5ed','',7);this.targets.push({kind:'move',axis:-1,point:origin,pivot,meters});
   const fallback=[[1,0],[0,-1],[0,1]],vertical=minus(view.project(center.clone().addScaledVector(axes[1],meters*55).toArray()),origin);
   for(const [axis,vector] of axes.entries()){
    const projected=minus(view.project(center.clone().addScaledVector(vector,meters*55).toArray()),origin);
    const span=Math.hypot(...projected);
    let dir=span<12?fallback[axis]:projected.map(n=>n/span);
    if(axis!==1&&Math.hypot(...vertical)<12&&dir[1]<-.95)dir=dir.map(n=>-n);
    const end=origin.map((p,i)=>p+dir[i]*53);
    line(origin,end,colors[axis]);knob(end,colors[axis],labels[axis],8);
    this.targets.push({kind:'move',axis,point:end,from:origin,pivot,meters,dir,fallback:span<12});
   }
  }else{
   const rotationAxes=roadForward?[[1,axes[1],'Y'],[0,new T.Vector3(...roadForward),'B'],
    [2,new T.Vector3(-roadForward[2],0,roadForward[0]),'P']]:axes.map((normal,axis)=>[axis,normal,labels[axis]]);
   for(const [axis,normal,mark] of rotationAxes){
    const u=roadForward&&axis!==1?axes[1]:axes[(axis+1)%3];
    const v=normal.clone().cross(u),radius=meters*(36+axis*8);
    const points=Array.from({length:73},(_,i)=>{
     const angle=i*Math.PI/36;
     return view.project(center.clone().addScaledVector(u,Math.cos(angle)*radius).addScaledVector(v,Math.sin(angle)*radius).toArray());
    });
    for(let i=1;i<points.length;i++)line(points[i-1],points[i],colors[axis],1.4);
    const index=points.reduce((best,p,i)=>p[0]+(axis-1)*p[1]>points[best][0]+(axis-1)*points[best][1]?i:best,0);
    knob(points[index],colors[axis],mark,8);
    this.targets.push({kind:'rotate',axis,normal,point:points[index],points,pivot,meters,origin});
   }
  }
 }
 hit(e){
  const p=xy(e),score=(target)=>Math.hypot(...minus(p,target.point));
  const nodes=this.targets.filter(t=>score(t)<10).sort((a,b)=>score(a)-score(b));
  if(nodes.length)return nodes[0];
  let best=null,closest=6;
  for(const t of this.targets){
   const points=t.points??(t.from?[t.from,t.point]:[]);
   for(let i=1;i<points.length;i++){
    const d=segmentDistance(p,points[i-1],points[i]);
    if(d<closest){closest=d;best=t;}
   }
  }
  return best;
 }
 start(target,e){
  const drag={...target,start:xy(e),origin:new T.Vector3(...target.pivot)};
  drag.initial=this.read(drag,e);
  return drag;
 }
 read(drag,e){
  const ray=this.view.pointerRay(e);
  if(drag.kind==='rotate'||drag.axis===-1){
   const normal=drag.normal??axes[1];
   if(Math.abs(ray.direction.dot(normal))<.16)return null;
   const plane=new T.Plane().setFromNormalAndCoplanarPoint(normal,drag.origin);
   const point=ray.intersectPlane(plane,new T.Vector3());
   return point?.sub(drag.origin)??null;
  }
  const axis=axes[drag.axis],cosine=axis.dot(ray.direction),denominator=1-cosine*cosine;
  if(drag.fallback||denominator<.05)return null;
  const offset=ray.origin.clone().sub(drag.origin);
  return (offset.dot(axis)-cosine*offset.dot(ray.direction))/denominator;
 }
 delta(drag,e){
  const next=this.read(drag,e),delta=minus(xy(e),drag.start),axis=axes[drag.axis];
  if(drag.kind==='rotate'){
   if(next&&drag.initial&&next.lengthSq()>.01&&drag.initial.lengthSq()>.01)
    return Math.atan2(drag.initial.clone().cross(next).dot(drag.normal),drag.initial.dot(next));
   const tangent=minus(drag.start,this.view.project(drag.pivot));
   const n=Math.hypot(...tangent);
   return n>8?dot(delta,[-tangent[1]/n,tangent[0]/n])/48:delta[0]/48;
  }
  if(drag.axis===-1)return next&&drag.initial?next.sub(drag.initial).toArray():[0,0,0];
  const amount=next!==null&&drag.initial!==null?next-drag.initial:dot(delta,drag.dir)*drag.meters;
  return axis.clone().multiplyScalar(amount).toArray();
 }
}
