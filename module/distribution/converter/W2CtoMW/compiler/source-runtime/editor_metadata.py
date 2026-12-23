"""Exact Editor wall transforms and native-indexed original W2C road selection.

Derivatives are optional Editor helper assets; no game, save or existing MOD
is written. All placement/road bytes come from fingerprinted original inputs.
"""
import argparse,hashlib,json,struct,sys
from pathlib import Path
import numpy as np
from collections import defaultdict
from scipy.spatial import cKDTree
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'source-world'))
from source_ir import Container,Cursor
from calculate_port import read_graph

def digest(p):
    with Path(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def main():
    p=argparse.ArgumentParser();p.add_argument('--authoring',required=True);p.add_argument('--meshes',required=True);p.add_argument('--original-master',required=True);p.add_argument('--native-master',required=True);p.add_argument('--output',required=True);a=p.parse_args()
    out=Path(a.output)
    if out.exists():raise ValueError('Immutable Editor metadata output exists')
    out.mkdir(parents=True);scene=Container(a.authoring,'scenes');placements=[]
    for key in scene.entries:
        c=Cursor(scene.get(key));head=c.take(32)
        if bytes(head[:8])!=b'W2TSCN1\0':raise ValueError('Target scene identity')
        section,ni,nv,_=struct.unpack_from('<4I',head,16);infos=[]
        for _ in range(ni):solid,n=c.values('<II');c.take(n);c.align();infos.append(solid)
        for index in range(nv):
            flags,info=c.values('<Ii');matrix=c.values('<16f');c.take(24)
            if not 0<=info<len(infos):raise ValueError('Target model reference')
            if infos[info] in (0x54a4fc3f,0x54b22557):placements.append(dict(section=section,index=index,nativeModel=f'{infos[info]:08X}',nativeMatrix=list(matrix)))
        c.end()
    raw=Path(a.meshes).read_bytes();count=struct.unpack_from('<I',raw,4)[0];rows=[];at=8
    for _ in range(count):
        section,index,model,flags,mc,vc,ic=struct.unpack_from('<7I',raw,at);at+=52+mc*44+vc*24+ic*4;rows.append((section,index,model))
    expected={(r['section'],r['index'],int(r['nativeModel'],16)) for r in placements}
    if at!=len(raw) or len(expected)!=len(placements) or expected!=set(rows):raise ValueError('Exact wall reference coverage differs')
    refs=dict(schema=1,meshSha256=hashlib.sha256(raw).hexdigest(),targetSourceSha256=digest(Path(a.authoring)/'scenes.sourceir'),placements=placements)
    (out/'barrier-references.json').write_text(json.dumps(refs,separators=(',',':'))+'\n',encoding='utf-8')
    original=Path(a.original_master);native=Path(a.native_master)
    if digest(original)!='461135c8b52fd2db27fe27bd53bd44ec126785299baa9cae5fc3ecc26eb3852d':raise ValueError('Original X360 master identity')
    wp,we,_=read_graph(original.read_bytes());np_,ne,_=read_graph(native.read_bytes());wp+=np.array([-546.,0.,-6016.])
    # Reproduce the compiler's exact horizontal registration, then verify the
    # complete native 3D coordinates before selecting any native edge IDs.
    distance,nearest=cKDTree(wp[:,[0,2]]).query(np_[:,[0,2]]);mapping={int(j):i for i,j in enumerate(nearest) if distance[i]<.02}
    if len(mapping)!=len(wp) or max(np.linalg.norm(np_[i]-wp[j],axis=-1) for j,i in mapping.items())>.003:raise ValueError('Original W2C road coordinates differ')
    pairs=defaultdict(list)
    for i,e in enumerate(ne):pairs[tuple(sorted(map(int,e)))].append(i)
    selected=[]
    for a,b in we:
        candidates=pairs[tuple(sorted((mapping[int(a)],mapping[int(b)])))]
        if not candidates:raise ValueError('Original W2C parallel edge coverage differs')
        selected.append(candidates.pop(0))
    if len(set(selected))!=len(we):raise ValueError('Original W2C road edge identity differs')
    classification=dict(schema=1,roadSha256=digest(native),sourceMasterSha256=digest(original),worldEdges=sorted(selected),originalNodes=len(wp),originalSegments=len(we),nativeNodes=len(np_),nativeSegments=len(ne))
    (out/'road-classification.json').write_text(json.dumps(classification,separators=(',',':'))+'\n',encoding='utf-8')
    print(json.dumps(dict(passed=True,wallReferences=len(rows),worldEdges=len(selected),gameWritten=False)))
if __name__=='__main__':main()
