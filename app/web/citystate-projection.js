import * as T from 'three';
import {GLTFExporter} from './vendor/addons/exporters/GLTFExporter.js';
import {copyFaceGeometry} from './mesh-copy.js';

const kinds=new Set(['meshPart','object','road','junction','groundPatch']);
export const canProjectToCitystate=items=>items.some(item=>kinds.has(item.kind));
const maxBytes=256*1024*1024;

export function projectionBase64(bytes){
 let value='';
 for(let offset=0;offset<bytes.length;offset+=16384)
  value+=String.fromCharCode(...bytes.subarray(offset,offset+16384));
 return btoa(value);
}

function appendParts(parts,copies,layer,key){
 for(const part of copies){
  part.name=part.material?.userData.classificationLayer??layer;
  if(key)part.userData.textureKey=key;
  parts.push(part);
 }
}

function addVisible(root,parts,layer,instance){
 if(!root?.visible)return;
 root.traverseVisible(mesh=>{
  if(!mesh.isMesh||mesh.userData.technical)return;
  if(mesh.isInstancedMesh){
   if(instance===undefined)return;
   mesh.updateWorldMatrix(true,false);
   const placed=new T.Mesh(mesh.geometry,mesh.material);
   mesh.getMatrixAt(instance,placed.matrix);
   placed.matrix.premultiply(mesh.matrixWorld);
   placed.matrixAutoUpdate=false;
   appendParts(parts,copyFaceGeometry({mesh:placed}),mesh.userData.layer??layer);
  }else appendParts(parts,copyFaceGeometry({mesh}),mesh.userData.layer??layer);
 });
}

function collectSelection(view,items,parts){
 const objectIds=new Set(items.filter(item=>item.kind==='object').map(item=>item.id));
 const roadIds=new Set(items.filter(item=>item.kind==='road').map(item=>item.id));
 const junctionIds=new Set(items.filter(item=>item.kind==='junction').map(item=>item.id));
 const patchIds=new Set(items.filter(item=>item.kind==='groundPatch').map(item=>item.id));
 const chosen=new Map();
 for(const item of items){
  if(item.kind!=='meshPart'||item.key.startsWith('object:')&&objectIds.has(item.key.split(':',3)[1]))continue;
  if(item.faces===null||chosen.get(item.key)===null)chosen.set(item.key,null);
  else{
   const faces=chosen.get(item.key)??new Set();
   for(const face of item.faces??[])faces.add(face);
   chosen.set(item.key,faces);
  }
 }
 for(const [key,faces] of chosen){
  const entry=view.meshEntry(key);
  if(!entry)throw Error('選択メッシュが読み込まれていません。');
  if(entry.mesh.visible)appendParts(parts,copyFaceGeometry(entry,faces),entry.mesh.userData.layer??'mesh',key);
 }
 if(objectIds.size)for(const root of view.items.children){
  if(root.isInstancedMesh){
   for(const [index,id] of (root.userData.ids??[]).entries())if(objectIds.has(id))addVisible(root,parts,'object',index);
  }else if(objectIds.has(root.userData.id))addVisible(root,parts,'object');
 }
 for(const root of view.roads.children)
  if(roadIds.has(root.userData.id)||junctionIds.has(root.userData.junction))addVisible(root,parts,'roads');
 for(const mesh of view.terrainMeshes)if(patchIds.has(mesh.userData.patch))addVisible(mesh,parts,'terrain');
}

async function imageFor(view,source,key){
 if(!source.isCompressedTexture)return source.clone();
 const sample=key?await view.sampleMeshTexture(key):null;
 if(!sample)return null;
 const texture=await new T.TextureLoader().loadAsync(sample.data);
 texture.flipY=source.flipY;
 texture.wrapS=source.wrapS;texture.wrapT=source.wrapT;
 return texture;
}

export async function exportCitystateProjection(view,items,name){
 const parts=[],materials=new Map(),textures=new Map(),missing=new Set();
 try{
  collectSelection(view,items,parts);
  const visible=parts.filter(part=>part.material?.visible!==false);
  if(!visible.length)throw Error('投影できるメッシュを選択してください。');
  const bounds=new T.Box3(),scene=new T.Scene();
  scene.name=name;
  let vertices=0,triangles=0;
  for(const {geometry} of visible){
   geometry.computeBoundingBox();bounds.union(geometry.boundingBox);
   vertices+=geometry.attributes.position.count;
   triangles+=geometry.index.count/3;
  }
  if(visible.length>32000||vertices>8000000||triangles>12000000)
   throw Error('投影範囲が大きすぎます。範囲を分けて書き出してください。');
  const center=bounds.getCenter(new T.Vector3());center.y=0;
  scene.userData.zlProjection={version:1,units:'m',center:center.toArray()};
  for(const part of visible){
   const {geometry,material}=part;
   const source=material.map;
   if(source&&!textures.has(source)){
    let texture=null;
    try{texture=await imageFor(view,source,part.userData.textureKey);}catch{/* Keep the material's base color. */}
    if(texture){
     texture.offset.set(0,0);texture.repeat.set(1,1);texture.center.set(0,0);texture.rotation=0;
     texture.channel=0;texture.colorSpace=T.SRGBColorSpace;texture.matrixAutoUpdate=true;texture.updateMatrix();
    }else missing.add(source);
    textures.set(source,texture);
   }
   const uv=geometry.getAttribute(source?.channel?`uv${source.channel}`:'uv');
   const map=uv&&source?textures.get(source):null;
   if(map){
    if(source.matrixAutoUpdate)source.updateMatrix();
    const point=new T.Vector2();
    for(let i=0;i<uv.count;i++){
     point.fromBufferAttribute(uv,i).applyMatrix3(source.matrix);
     uv.setXY(i,point.x,point.y);
    }
    geometry.setAttribute('uv',uv);
   }
   for(const attr of Object.keys(geometry.attributes))if(!['position','normal','uv','color'].includes(attr))geometry.deleteAttribute(attr);
   const vertexColors=geometry.hasAttribute('color');
   const key=`${material.id}:${Boolean(map)}:${vertexColors}`;
   if(!materials.has(key))materials.set(key,new T.MeshStandardMaterial({
    color:material.color??0xffffff,map:map??null,vertexColors,opacity:material.opacity,transparent:material.transparent,
    alphaTest:material.alphaTest,side:material.side,roughness:1,metalness:0
   }));
   part.material=materials.get(key);
   part.userData={};
   geometry.translate(-center.x,0,-center.z);
   if(!geometry.hasAttribute('normal'))geometry.computeVertexNormals();
   scene.add(part);
  }
  const bytes=new Uint8Array(await new GLTFExporter().parseAsync(scene,{binary:true,onlyVisible:true,maxTextureSize:2048}));
  if(bytes.length>maxBytes)throw Error('投影ファイルが256 MiBを超えました。範囲を分けて書き出してください。');
  return {bytes,triangles,missingTextures:missing.size};
 }finally{
  for(const part of parts)part.geometry.dispose();
  for(const material of materials.values())material.dispose();
  for(const texture of textures.values())texture?.dispose();
 }
}
