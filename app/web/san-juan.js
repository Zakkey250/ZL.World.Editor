// Original World United visibility sections, including the offshore LODs.
export const sanJuanSection=id=>(id>=1101&&id<=1132)||(id>=1501&&id<=1532);

const islandCandidates=new WeakMap();
export const sanJuanRoad=([x,,z])=>x>=760&&x<=1980&&z>=360&&z<=1120;

// Some mainland approach nodes are in the same bounding rectangle. Follow
// the connected component so deleting the island keeps those links.
export function sanJuanNodeIds(routes){
 if(!routes?.nodes||!routes.edges)return new Set();
 if(islandCandidates.has(routes))return islandCandidates.get(routes);
 const adjacent=routes.nodes.map(()=>[]);
 for(const [a,b] of routes.edges){adjacent[a].push(b);adjacent[b].push(a);}
 const seen=new Set();
 let island=new Set();
 for(const [root,point] of routes.nodes.entries()){
  if(seen.has(root)||!sanJuanRoad(point))continue;
  const members=[root];seen.add(root);
  for(let i=0;i<members.length;i++)for(const neighbor of adjacent[members[i]])if(!seen.has(neighbor)){
   seen.add(neighbor);members.push(neighbor);
  }
  if(members.length===273&&members.every(id=>sanJuanRoad(routes.nodes[id]))){
   island=new Set(members);break;
  }
 }
 islandCandidates.set(routes,island);
 return island;
}

export function omitSanJuanRoutes(routes){
 if(!routes)return routes;
 const island=sanJuanNodeIds(routes);
 const nodes=[],remap=new Map(),edges=[],links=[];
 for(const [i,node] of routes.nodes.entries())if(!island.has(i)){
  remap.set(i,nodes.length);nodes.push(node);
 }
 for(const [i,[a,b]] of routes.edges.entries())if(remap.has(a)&&remap.has(b)){
  edges.push([remap.get(a),remap.get(b)]);links.push(routes.links?.[i]);
 }
 return {...routes,nodes,edges,links};
}
