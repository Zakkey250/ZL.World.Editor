import {decodePage} from './page.js';

self.onmessage=({data})=>{
 try{
  const scene=decodePage(new Uint8Array(data),{installed:true});
  const transfer=scene.clusters.flatMap(cluster=>['positions','normals','colors','uv','indices'].map(key=>cluster[key].buffer));
  self.postMessage({scene},transfer);
 }catch(error){self.postMessage({error:error.message});}
};
