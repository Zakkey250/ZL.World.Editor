import {cubic,distance,mix,profiles} from './model.js';

export function fitRoads(segments,type,elevation,surfaceAt){
 const fitted=[],positions=new Map();
 for(const segment of segments){
  const {a,b,c1,c2}=segment;
  const [lanes,width, ,structure]=profiles[segment.type??type];
  const elevated=elevation!==0||Boolean(structure)||segment.manualGrade;
  const anchor=point=>{
   if(point.id||point.road)return point;
   if(positions.has(point))return positions.get(point);
   const [x,y,z]=point.p,offset=point.offset??elevation,base=surfaceAt(x,z,y-offset);
   const result=base===null?null:{...point,p:[x,base+offset,z]};
   positions.set(point,result);
   return result;
  };
  const from=anchor(a),to=anchor(b);
  if(!from||!to)return null;
  const controls=[from.p,c1??mix(from.p,to.p,1/3),c2??mix(from.p,to.p,2/3),to.p];
  const length=controls.slice(1).reduce((sum,p,i)=>sum+distance(p,controls[i]),0);
  const next={...segment,a:from,b:to};
  if(!elevated){
   const count=Math.min(1024,Math.max(2,Math.ceil(length/2.5))),profile=[0];
   let reference=from.p[1];
   for(let i=1;i<count;i++){
    const t=i/count,p=cubic(controls,t),height=surfaceAt(p[0],p[2],reference);
    if(height===null||Math.abs(height-reference)>3)return null;
    const q=cubic(controls,t+.001),d=Math.hypot(q[0]-p[0],q[2]-p[2]);
    if(d>.0001){
     const half=lanes*width*.38, x=-(q[2]-p[2])/d*half,z=(q[0]-p[0])/d*half;
     for(const sign of [-1,1]){
      const side=surfaceAt(p[0]+x*sign,p[2]+z*sign,height);
      if(side===null||Math.abs(side-height)>4)return null;
     }
    }
    profile.push(height-p[1]);reference=height;
   }
   if(Math.abs(to.p[1]-reference)>3)return null;
   profile.push(0);
   next.groundProfile=profile;
  }
  fitted.push(next);
 }
 return fitted;
}
