// File-backed W2GPAGE2 clusters. All offsets refer to the page, never to host memory.
const crcTable=Uint32Array.from({length:256},(_,v)=>{
 for(let i=0;i<8;i++)v=(v>>>1)^((v&1)?0xedb88320:0);
 return v>>>0;
});
function crc32(bytes){let n=0xffffffff;for(const b of bytes)n=(n>>>8)^crcTable[(n^b)&255];return (n^0xffffffff)>>>0;}
function requirePage(test,why){if(!test)throw Error('W2C ページの読込エラー · '+why);}
function unpack(block,length){
 const out=new Uint8Array(length);let i=0,j=0;
 function size(n){if(n!==15)return n;let b;do{requirePage(i<block.length,'LZ4 length');b=block[i++];n+=b;}while(b===255);return n;}
 while(i<block.length){
  const token=block[i++],literal=size(token>>4);
  requirePage(i+literal<=block.length&&j+literal<=length,'literal range');
  out.set(block.subarray(i,i+literal),j);i+=literal;j+=literal;if(i===block.length)break;
  requirePage(i+2<=block.length,'match offset');const dist=block[i]|block[i+1]<<8;i+=2;
  const count=size(token&15)+4;requirePage(dist>0&&dist<=j&&j+count<=length,'match range');
  for(let k=0;k<count;k++,j++)out[j]=out[j-dist];
 }
 requirePage(j===length,'decoded length');return out;
}
export function decodePage(bytes,{installed=false}={}){
 requirePage(bytes.length>=256&&new TextDecoder().decode(bytes.subarray(0,8))==='W2GPAGE2','magic');
 const v=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength),u=i=>v.getUint32(i,true),q=i=>Number(v.getBigUint64(i,true));
 const header=Uint8Array.from(bytes.subarray(0,256));header.fill(0,200,204);
 requirePage(u(8)===1&&u(12)===256&&q(104)===bytes.length&&crc32(header)===u(200),'header');
 const count=u(20),ct=q(56),payload=q(208);
 requirePage(count<=65536&&ct===256&&ct+count*128<=payload&&payload<=bytes.length&&crc32(bytes.subarray(256,payload))===u(204),'cluster table');
 const bound=Array.from({length:6},(_,i)=>v.getFloat32(112+4*i,true));requirePage(bound.every(Number.isFinite),'bounds');
 const pivot=installed?[0,0,0]:[(bound[0]+bound[3])/2,bound[2],-(bound[1]+bound[4])/2],clusters=[];
 const tables=Array.from({length:count},()=>[]);
 if(installed){
  const draws=u(32),spans=u(40),drawAt=q(64),spanAt=q(72);
  requirePage(drawAt===256+count*128&&spanAt===drawAt+draws*128&&spanAt+spans*32<=payload,'draw spans');
  for(let i=0;i<spans;i++){
   const at=spanAt+i*32,j=u(at),cluster=u(at+4),size=u(at+12),first=u(at+16);
   requirePage(j<draws&&cluster<count&&size>0&&size%3===0&&first%3===0,'draw span');
   const draw=drawAt+j*128;
   requirePage(u(draw)===j&&u(draw+116)<=1,'draw identity');
   const f=i=>v.getFloat32(draw+i,true);
   tables[cluster].push({hash:u(draw+4),first,size,blend:u(draw+116)===1,ordinal:j,owner:u(draw+112),
    bounds:[f(24),f(32),-f(40),f(36),f(44),-f(28)]});
  }
 }
 let total=0;
 for(let i=0;i<count;i++){
  const at=ct+i*128,start=q(at),stored=q(at+8),len=q(at+16),vc=u(at+24),ic=u(at+28),codec=u(at+36);
  total+=len;requirePage(total<=192*1024*1024&&len>0&&len<=1048576&&stored>0&&stored<=1048576&&start>=payload&&stored<=bytes.length-start,'block range');
  const packed=bytes.subarray(start,start+stored);requirePage(crc32(packed)===u(at+40),'packed CRC');
  requirePage(codec===1||codec===0&&len===stored,'codec');
  const data=codec===1?unpack(packed,len):packed;
  requirePage(crc32(data)===u(at+44)&&vc*40+ic*2<=len&&ic%3===0,'decoded mesh');
  if(!ic)continue;
  const d=new DataView(data.buffer,data.byteOffset,data.byteLength),f=k=>d.getFloat32(k,true);
  const positions=new Float32Array(vc*3),normals=new Float32Array(vc*3),colors=new Float32Array(vc*3),uv=new Float32Array(vc*2);
  for(let j=0;j<vc;j++){
   const b=j*40,p=[f(b)-pivot[0],f(b+8)-pivot[1],-f(b+4)-pivot[2]],n=[f(b+12),f(b+20),-f(b+16)];
   requirePage(p.every(Number.isFinite)&&n.every(Number.isFinite),'vertex');
   positions.set(p,j*3);normals.set(n,j*3);uv.set([f(b+28),installed?f(b+32):1-f(b+32)],j*2);
   const color=d.getUint32(b+24,true);colors.set([(color>>16&255)/255,(color>>8&255)/255,(color&255)/255],j*3);
  }
  const indices=new Uint16Array(ic);for(let j=0;j<ic;j++){indices[j]=d.getUint16(vc*40+j*2,true);requirePage(indices[j]<vc,'index');}
  const draws=tables[i];
  if(installed)requirePage(draws.every(draw=>draw.first+draw.size<=ic)&&draws.reduce((n,draw)=>n+draw.size,0)===ic,'span coverage');
  clusters.push({cluster:i,positions,normals,colors,uv,indices,draws});
 }
 requirePage(clusters.length>0,'empty mesh');return {section:u(16),pivot,clusters};
}
