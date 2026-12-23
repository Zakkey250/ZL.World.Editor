import * as T from 'three';
import {horizontalDistance} from './world-visibility.js';

export class CoastalLod {
 constructor(buffer,manifest,view,makeTexture){
  this.view=view;this.root=new T.Group();this.root.visible=false;this.meshes=[];
  this.cameraXZ={value:new T.Vector2()};this.materials=new Map();
  const d=new DataView(buffer),u=i=>d.getUint32(i,true),f=i=>d.getFloat32(i,true);
  const check=ok=>{if(!ok)throw Error('遠景 LOD のデータが無効です');};
  check(buffer.byteLength>=44&&new TextDecoder().decode(new Uint8Array(buffer,0,8))==='W2DLOD1\0'&&u(8)===1);
  const nt=u(12),refs=u(16),draws=u(20),nv=u(24),ni=u(28),nx=u(32);
  const drawAt=44+40*nt+8*refs,vertices=drawAt+36*draws,indices=vertices+40*nv;
  let cursor=indices+ni*4;
  check(nt>0&&nt<=8192&&refs===0&&draws===nt&&nx===2&&cursor<=buffer.byteLength&&manifest.keys.length===nt);
  this.far=f(40);
  check(this.far>=f(36)&&this.far<=10000);
  this.horizon=T.MathUtils.clamp(manifest.horizonMeters??this.far,this.far,10000);
  const positions=new Float32Array(nv*3),uvs=new Float32Array(nv*2),colors=new Float32Array(nv*3);
  for(let i=0;i<nv;i++){
   const at=vertices+i*40,color=u(at+24);
   positions.set([f(at),f(at+8),-f(at+4)],i*3);
   uvs.set([f(at+28),f(at+32)],i*2);
   colors.set([(color>>>16&255)/255,(color>>>8&255)/255,(color&255)/255],i*3);
  }
  const attributes={position:new T.BufferAttribute(positions,3),uv:new T.BufferAttribute(uvs,2),color:new T.BufferAttribute(colors,3)};
  const index=new Uint32Array(buffer,indices,ni);
  const maps=new Map();
  for(let i=0;i<nx;i++){
   check(cursor<=buffer.byteLength-24);
   const key=u(cursor),width=u(cursor+4),height=u(cursor+8),mips=u(cursor+12),format=u(cursor+16),size=u(cursor+20);
   cursor+=24;
   check(width>0&&width<=4096&&height>0&&height<=4096&&mips>0&&mips<=13&&size<=buffer.byteLength-cursor&&
    [0x31545844,0x33545844,0x35545844].includes(format));
   const texture=new ArrayBuffer(20+size),header=new DataView(texture);
   [width,height,format,0,mips].forEach((n,j)=>header.setUint32(4*j,n,true));
   new Uint8Array(texture,20).set(new Uint8Array(buffer,cursor,size));
   maps.set(key,makeTexture(texture));cursor+=size;
  }
  check(cursor===buffer.byteLength);
  for(let i=0;i<nt;i++){
   const at=drawAt+i*36,key=u(at),first=u(at+4),count=u(at+8);
   const region=Number(manifest.keys[i][0]),sea=key===0x89aa62ac;
   check(maps.has(key)&&count>0&&first+count<=ni&&region>=0&&region<=3);
   const tile=44+i*40;
   const bounds=[f(tile),f(tile+8),-f(tile+16),f(tile+12),f(tile+20),-f(tile+4)];
   const geometry=new T.BufferGeometry();
   for(const [name,attribute] of Object.entries(attributes))geometry.setAttribute(name,attribute);
   geometry.setIndex(new T.BufferAttribute(index.subarray(first,first+count),1));
   geometry.boundingBox=new T.Box3(new T.Vector3(...bounds.slice(0,3)),new T.Vector3(...bounds.slice(3)));
   geometry.boundingSphere=geometry.boundingBox.getBoundingSphere(new T.Sphere());
   const materialKey=key+':'+region;
   if(!this.materials.has(materialKey))this.materials.set(materialKey,this.material(maps.get(key),sea,region));
   const mesh=new T.Mesh(geometry,this.materials.get(materialKey));mesh.renderOrder=-5;
   this.meshes.push({mesh,bounds,region,sea});this.root.add(mesh);
  }
  // Keep water and coastal terrain in one depth pass. The detailed road and
  // shoreline then take precedence over this lower-resolution backdrop.
  this.maps=maps;view.backgroundScene.add(this.root);
 }
 material(map,sea,region){
  const material=new T.MeshBasicMaterial({map,side:T.DoubleSide,vertexColors:true});
  const scene=this.view;
  material.userData.reach={value:this.far};
  material.customProgramCacheKey=()=>sea?'coast-water':'coast-land';
  material.onBeforeCompile=shader=>{
   shader.uniforms.coastEye=this.cameraXZ;
   shader.uniforms.coastFar=material.userData.reach;
   shader.uniforms.coastTint=scene.sunsetTint;
   shader.vertexShader='varying vec2 zlCoastXZ;\n'+shader.vertexShader.replace('#include <project_vertex>',
    '#include <project_vertex>\nzlCoastXZ=(modelMatrix*vec4(transformed,1.0)).xz;');
   shader.fragmentShader='uniform vec2 coastEye; uniform float coastFar; uniform vec3 coastTint; varying vec2 zlCoastXZ;\n'+
    shader.fragmentShader.replace('#include <map_fragment>',
     '#include <map_fragment>\nfloat coastDistance=distance(coastEye,zlCoastXZ);\n'+
     'float coastOpacity=(1.0-smoothstep(coastFar*0.8,coastFar,coastDistance))*'+(sea?'1.0':'smoothstep(520.0,890.0,coastDistance)')+';\n'+
     'float dither=fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(0.06711056,0.00583715))));\n'+
     'if(coastOpacity<=dither) discard; diffuseColor.rgb*=coastTint;');
  };
  material.userData.region=region;
  return material;
 }
 update(eye,policy,enabled){
  this.root.visible=Boolean(policy&&enabled);
  if(!this.root.visible)return;
  this.cameraXZ.value.set(eye.x,eye.z);
  const cityReach=T.MathUtils.lerp(this.far,this.horizon,T.MathUtils.clamp((3600-eye.z)/480,0,1));
  for(const material of this.materials.values())material.userData.reach.value=material.userData.region===1?cityReach:this.far;
  for(const {mesh,bounds,sea,region} of this.meshes){
   const radius=region===1?cityReach:this.far;
   const dx=Math.max(Math.abs(bounds[0]-eye.x),Math.abs(bounds[3]-eye.x));
   const dy=Math.max(Math.abs(bounds[1]-eye.y),Math.abs(bounds[4]-eye.y));
   const dz=Math.max(Math.abs(bounds[2]-eye.z),Math.abs(bounds[5]-eye.z));
   mesh.visible=horizontalDistance(bounds,eye.x,eye.z)<radius**2&&(sea||dx*dx+dy*dy+dz*dz>520**2);
  }
 }
 dispose(){
  this.root.removeFromParent();
  for(const {mesh} of this.meshes)mesh.geometry.dispose();
  for(const material of this.materials.values())material.dispose();
  for(const texture of this.maps.values())texture.dispose();
 }
}
