import * as T from 'three';
const palettes={
 brick:['#87675a','#b68a6c','#514b44'],concrete:['#888b81','#c3baa6','#505b5e'],
 glass:['#536c77','#96a8ad','#2f4652'],industrial:['#767874','#a5a18d','#434f51'],
 stone:['#9d8972','#d8bea0','#525957']
};
export function seededRandom(seed){
 let state=2166136261;
 for(const ch of String(seed))state=Math.imul(state^ch.codePointAt(0),16777619);
 return ()=>{state=(Math.imul(state,1664525)+1013904223)>>>0;return state/4294967296;};
}
export function buildingStyle(prompt,random){
 const cues=[['brick',/brick|煉瓦|レンガ|赤れんが/i],['glass',/glass|ガラス|modern|タワー/i],
  ['industrial',/industrial|factory|warehouse|倉庫|工場/i],['concrete',/concrete|コンクリート|団地/i],
  ['stone',/stone|masonry|石造|石壁/i]];
 return cues.find(([,pattern])=>pattern.test(prompt))?.[0]??Object.keys(palettes)[Math.floor(random()*5)];
}
export async function referenceImage(data){
 if(!data)return null;
 if(typeof data!=='string'||data.length>4_000_000||!/^data:image\/(?:png|jpeg|webp);base64,[A-Za-z0-9+/]+={0,2}$/.test(data))
  throw Error('参照画像は 3 MB 以下の PNG / JPEG / WebP を指定してください');
 const img=new Image();img.src=data;await img.decode();
 if(img.width*img.height>24_000_000)throw Error('参照画像は 24 メガピクセル以内にしてください');
 return img;
}
function facade(width,height,floors,style,random,image,front){
 const [base,trim,glass]=palettes[style],can=document.createElement('canvas');
 can.width=512;can.height=floors>9?1024:512;
 const ctx=can.getContext('2d'),w=can.width,h=can.height,story=h/floors,bays=Math.max(2,Math.min(12,Math.round(width/3.2))),bay=w/bays;
 ctx.fillStyle=base;ctx.fillRect(0,0,w,h);
 if(image){
  const factor=Math.max(w/image.width,h/image.height),iw=factor*image.width,ih=factor*image.height;
  ctx.globalAlpha=front?.64:.19;ctx.drawImage(image,(w-iw)/2,(h-ih)/2,iw,ih);ctx.globalAlpha=1;
 }
 if(style==='brick'||style==='stone'){
  ctx.fillStyle='#302c2738';
  for(let y=4,j=0;y<h;y+=style==='brick'?9:19,j++){
   ctx.fillRect(0,y,w,1);
   for(let x=(j%2?9:0);x<w;x+=20)ctx.fillRect(x,y,1,style==='brick'?9:19);
  }
 }
 for(let i=0;i<4400;i++){
  const a=random();ctx.fillStyle=a<.55?'#0f161012':'#fff4dd10';
  ctx.fillRect(random()*w,random()*h,1+random()*7,1+random()*12);
 }
 for(let floor=0;floor<floors;floor++){
  const y=floor*story,ground=floor===floors-1;
  ctx.fillStyle=trim;ctx.fillRect(0,y+story*.85,w,Math.max(2,story*.07));
  ctx.fillStyle='#151e2360';ctx.fillRect(0,y+story*.92,w,Math.max(2,story*.035));
  for(let n=0;n<bays;n++){
   const x=n*bay+bay*.2,wy=y+story*.17,ww=bay*.6,wh=story*(ground?.64:.53);
   const g=ctx.createLinearGradient(x,wy,x+ww,wy+wh);
   g.addColorStop(0,random()<.16?'#d3b987':glass);g.addColorStop(.56,'#566466');g.addColorStop(.58,'#495c62');g.addColorStop(1,'#233133');
   ctx.fillStyle='#222728b8';ctx.fillRect(x-4,wy-2,ww+8,wh+8);
   ctx.fillStyle=trim;ctx.fillRect(x-3,wy-3,ww+6,wh+5);ctx.fillStyle=g;ctx.fillRect(x,wy,ww,wh);
   ctx.fillStyle='#d6d3bd45';ctx.fillRect(x+ww*.49,wy,2,wh);ctx.fillRect(x,wy+wh*.5,ww,1);
   if(ground&&front&&n===Math.floor(bays/2)){ctx.fillStyle='#242e2e';ctx.fillRect(x+ww*.22,wy+wh*.2,ww*.55,story*.63);}
  }
 }
 const shade=ctx.createLinearGradient(0,0,w,h);
 shade.addColorStop(0,'#ece1d416');shade.addColorStop(1,'#110f132f');ctx.fillStyle=shade;ctx.fillRect(0,0,w,h);
 const texture=new T.CanvasTexture(can);texture.colorSpace=T.SRGBColorSpace;texture.anisotropy=4;
 return new T.MeshStandardMaterial({map:texture,roughness:.92});
}
export function facadeBuilding({width,depth,floors,style,seed,image}){
 const random=seededRandom(seed),height=floors*(style==='industrial'?4.4:3.2),root=new T.Group();
 const walls=[depth,depth,0,0,width,width].map((w,i)=>w?facade(w,height,floors,style,random,image,i===4):
  new T.MeshStandardMaterial({color:i===2?'#59605c':'#4a4d47',roughness:.96}));
 const body=new T.Mesh(new T.BoxGeometry(width,height,depth),walls);body.position.y=height/2;root.add(body);
 const trim=new T.MeshStandardMaterial({color:palettes[style][1],roughness:1});
 const rim=new T.Mesh(new T.BoxGeometry(width+.25,.28,depth+.25),trim);rim.position.y=height;root.add(rim);
 const roof=new T.Mesh(new T.BoxGeometry(width*.23,.95,depth*.22),walls[2]);
 roof.position.set(width*.16,height+.55,-depth*.17);root.add(roof);
 root.traverse(o=>{if(o.isMesh)o.castShadow=o.receiveShadow=true;});
 return root;
}
