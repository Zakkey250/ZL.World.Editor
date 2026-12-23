"""Original Carbon FE triangles and original W2C road-location geometry."""
from collections import Counter
import hashlib,json,re,struct,sys
from pathlib import Path
import numpy as np
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'source-world'))
from master import graph
from world_map_compile import bh
NUMBER=r'[-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[Ee][-+]?\d+)?'
def main(attributes,master,output):
    output=Path(output);output.mkdir(parents=True,exist_ok=True)
    if (output/'regions.bin').exists():raise ValueError('Immutable source region trial exists')
    attribute_bytes=Path(attributes).read_bytes();rows={(r['class'],r['name']):r for r in json.loads(attribute_bytes)['rows']};regions=[];area_bytes=bytearray(struct.pack('<3I',0x47523257,1,4))
    for name,tag in [('area_muscle',2),('area_tuner',3),('area_exotic',4),('area_casino',5)]:
        fields=rows['gameplay',name]['fields']
        if fields['LocalizationTag']!=str(tag):raise ValueError('Original area localization identity')
        point_text=fields['MapCurvePoint'];matches=list(re.finditer(r'X: ('+NUMBER+r') \| Y: ('+NUMBER+r')',point_text));indices=[tuple(map(int,m)) for m in re.findall(r'mPoint1: (\d+) \| mPoint2: (\d+) \| mPoint3: (\d+)',fields['MapTriangle'])]
        if not matches or not indices or len(indices)>=2048:raise ValueError('Original FE area geometry fields')
        points=np.array([[np.float32(m[1]),np.float32(m[2])] for m in matches],'<f4');points+=np.array([-6016,546],'<f4')
        if not np.isfinite(points).all() or any(max(t)>=len(points) for t in indices):raise ValueError('Original FE area triangle references')
        h=bh(f'AREA_NAME_{tag:03d}');triangles=np.ascontiguousarray(points[np.array(indices)]);regions.append(dict(name=name,hash=h,triangles=triangles,sourcePoints=len(points)));area_bytes.extend(struct.pack('<II',h,len(triangles)));area_bytes.extend(triangles.tobytes())
    (output/'regions.bin').write_bytes(area_bytes)
    def area(x,z):
        for region in regions:
            for t in region['triangles']:
                q=t.astype('f8');p=np.array([z,-x]);cross=np.array([np.cross(q[(i+1)%3]-q[i],p-q[i]) for i in range(3)]);signed=np.cross(q[1]-q[0],q[2]-q[0])
                if abs(signed)>.001 and (cross.min()>=-.001 or cross.max()<=.001):return region['hash']
        return 0
    master_bytes=Path(master).read_bytes();g=graph(master_bytes);nodes=g['nodes'].astype('f8')+[-546,0,-6016];nodes=np.asarray(nodes,'<f4');segments=g['tables']['RNsg'];roads=g['tables']['RNrd'];voice=[struct.unpack_from('<H',roads['raw'],i*8+6)[0] for i in range(roads['count'])];records=[];voices=Counter();outside=0
    # Precompute the immutable region triangles in one vectorized query. This
    # retains authored degenerate padding triangles but never matches them.
    triangles=np.concatenate([r['triangles'] for r in regions]).astype('f8');owners=np.concatenate([np.full(len(r['triangles']),r['hash'],dtype='<u4') for r in regions]);edges=np.roll(triangles,-1,axis=1)-triangles;signed=edges[:,0,0]*(-edges[:,2,1])-edges[:,0,1]*(-edges[:,2,0]);valid=np.abs(signed)>.001
    def locate(p):
        point=np.array([p[2],-p[0]]);d=point-triangles;cross=edges[:,:,0]*d[:,:,1]-edges[:,:,1]*d[:,:,0];hit=valid&((cross.min(1)>=-.001)|(cross.max(1)<=.001));ids=np.flatnonzero(hit);return int(owners[ids[0]]) if len(ids) else 0
    for i,(a,b) in enumerate(g['edges']):
        p,q=nodes[a],nodes[b];h=locate((p.astype('f8')+q.astype('f8'))/2) or locate(p) or locate(q)
        if not h:outside+=1;continue
        road=struct.unpack_from('<H',segments['raw'],i*22+6)[0]
        if road>=len(voice) and road!=65535:raise ValueError('Original road-name table reference')
        v=voice[road] if road<len(voice) else 0
        if v>101:raise ValueError('Original road voice outside supported native range')
        records.append(struct.pack('<6f3I',*p,*q,i,v,h));voices[v]+=1
    packed=struct.pack('<4I',0x44523257,1,len(records),36)+b''.join(records);(output/'police-roads.bin').write_bytes(packed);report=dict(originalAttributeAuditSha256=hashlib.sha256(attribute_bytes).hexdigest(),originalMasterSha256=hashlib.sha256(master_bytes).hexdigest(),areas=[dict(name=r['name'],hash=f'{r["hash"]:08x}',sourcePoints=r['sourcePoints'],triangles=len(r['triangles'])) for r in regions],sourceNodes=len(nodes),sourceSegments=len(g['edges']),cityRoadSegments=len(records),outsideAuthoredAreaSegments=outside,sourceVoiceIdCounts=dict(voices),namedVoiceImported=False,regionSha256=hashlib.sha256(area_bytes).hexdigest(),roadSha256=hashlib.sha256(packed).hexdigest(),gameAccepted=False);(output/'region-summary.json').write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(report))
if __name__=='__main__':main(*sys.argv[1:])
