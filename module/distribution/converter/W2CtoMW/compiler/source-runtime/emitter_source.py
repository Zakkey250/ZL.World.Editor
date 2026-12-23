"""Typed original ambient emitters; immutable matrices and 48-byte triggers."""
from collections import Counter
import hashlib,json,struct,sys
from pathlib import Path
import numpy as np
P=Path(__file__).resolve().parents[1];sys.path.insert(0,str(P/'source-world'))
from source_ir import Container
def main(source,attributes,output):
    bank=Container(source,'systems');attributes=json.loads(Path(attributes).read_bytes());names={r['hash'].lower():r['name'] for r in attributes['rows'] if r['class']=='emittergroup'};rows=[];missing=[];output=Path(output);output.mkdir(parents=True,exist_ok=True)
    for key,row in bank.entries.items():
        o=row['metadata']['origin']
        if o['chunk']!='0003bc00':continue
        data=bank.get(key);pad=(-(o['offset']+8))%16;p=data[pad:]
        if len(p)<16:raise ValueError('Source emitter header bounds')
        reserved,version,count,section=struct.unpack_from('<4I',p)
        if reserved or version!=5 or count>=10000:raise ValueError('Original emitter version/count')
        at=16
        for i in range(count):
            if at+80>len(p):raise ValueError('Original emitter record bounds')
            h,blank=struct.unpack_from('<II',p,at);sid,extra=struct.unpack_from('<HH',p,at+8);pointer=struct.unpack_from('<I',p,at+12)[0];size=80+48*extra
            if blank or pointer or at+size>len(p) or extra>80:raise ValueError('Original emitter exact dimensions/pointers')
            raw=bytes(p[at:at+size]);matrix=struct.unpack_from('<16f',raw,16)
            if not np.isfinite(matrix).all():raise ValueError('Original emitter matrix nonfinite')
            name=names.get(f'{h:08x}')
            if name is None:missing.append(dict(groupHash=f'{h:08x}',source=key,ordinal=i))
            rows.append(dict(hash=f'{h:08x}',name=name,section=sid,extra=extra,matrix=matrix,source=key,ordinal=i,sourceRecordSha256=hashlib.sha256(raw).hexdigest(),raw=raw.hex()));at+=size
        if at!=len(p):raise ValueError('Original emitter trailing bytes')
    path=output/'source-emitters.jsonl'
    if path.exists():raise ValueError('Immutable emitter source exists')
    path.write_text(''.join(json.dumps(r,separators=(',',':'))+'\n' for r in rows),encoding='utf-8');(output/'emitter-groups.json').write_text(json.dumps(sorted({r['name'] for r in rows if r['name']}),indent=2),encoding='utf-8');(output/'source-emitter-summary.json').write_text(json.dumps(dict(records=len(rows),groups=len({r['hash'] for r in rows}),triggers=sum(r['extra'] for r in rows),missingOriginalGroups=missing),indent=2),encoding='utf-8');print(json.dumps(dict(records=len(rows),groups=len({r['hash'] for r in rows}),triggers=sum(r['extra'] for r in rows),missingOriginalGroups=len(missing))))
if __name__=='__main__':main(*sys.argv[1:])
