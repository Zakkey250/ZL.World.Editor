import * as T from 'three';

// Temporary render substitutions: inspection never changes authored materials,
// picking visibility, saved projects, or export data.
export class LayerBlink {
 constructor(){this.layers=new Set();this.copies=new Map();this.states=new Map();this.arrays=new WeakMap();this.tint=new T.Color(0xb947ff);}
 set(layer,on){if(on)this.layers.add(layer);else this.layers.delete(layer);if(!this.layers.size)this.clear();}
 clear(){for(const copy of this.copies.values())copy.dispose();this.copies.clear();this.states.clear();this.arrays=new WeakMap();}
 apply(roots,time){
  if(!this.layers.size)return ()=>{};
  const restore=[],used=new Set(),lit=time%1000<500;
  const visit=(node,inherited)=>{
   if(!node.visible)return;
   const layer=node.userData.layer??inherited;
   if(node.material){
    const original=node.material;
    const map=source=>{
     if(!source.visible||!this.layers.has(source.userData.classificationLayer??layer))return source;
     let copy=this.copies.get(source);
     if(!copy){copy=source.clone();this.copies.set(source,copy);}
     if(!used.has(source)){
      const key=[source.version,source.opacity,source.color?.r,source.color?.g,source.color?.b,source.side].join(':');
      if(this.states.get(source)!==key){
       copy.copy(source);copy.onBeforeCompile=source.onBeforeCompile;
       copy.customProgramCacheKey=source.customProgramCacheKey.bind(source);
       copy.color?.lerp(this.tint,.75);
       if(copy.emissive){copy.emissive.set(0x9b26ed);copy.emissiveIntensity=1;}
       this.states.set(source,key);
      }
      copy.visible=source.visible&&lit;used.add(source);
     }
     return copy;
    };
    let replacement;
    if(Array.isArray(original)){
     let cached=this.arrays.get(original);if(!cached){cached=original.slice();this.arrays.set(original,cached);}
     cached.length=original.length;let changed=false;
     for(let i=0;i<original.length;i++){cached[i]=map(original[i]);changed||=cached[i]!==original[i];}
     replacement=changed?cached:original;
    }else replacement=map(original);
    if(replacement!==original){node.material=replacement;restore.push(node,original);}
   }
   for(const child of node.children)visit(child,layer);
  };
  for(const root of roots)visit(root,null);
  for(const [source,copy] of this.copies)if(!used.has(source)){copy.dispose();this.copies.delete(source);this.states.delete(source);}
  return ()=>{for(let i=0;i<restore.length;i+=2)restore[i].material=restore[i+1];};
 }
}
