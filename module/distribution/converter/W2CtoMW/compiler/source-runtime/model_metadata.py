"""Retain complete source material/index metadata outside sampled GPU buffers.

The GPU stream deliberately omits rejected primitives. This companion keeps
their original indices as well as every source material field/name. Together
with GPU correspondence and vertex auxiliaries it reconstructs the source IR.
"""
import hashlib,json,struct,sys
from pathlib import Path
P=Path(__file__).resolve().parents[1];sys.path.insert(0,str(P/'source-world'))
from source_ir import Container

def convert(data):
    if bytes(data[:8])!=b'W2SMOD1\0':raise ValueError('Source model IR signature')
    sets=struct.unpack_from('<I',data,20)[0];at=128;dimensions=[]
    if not 0<sets<=128:raise ValueError('Source model vertex-set count')
    for i in range(sets):
        count,stride=struct.unpack_from('<II',data,at)
        if stride!=80 or count>10000000 or at+8+count*80>len(data):raise ValueError('Source vertex-set dimensions')
        dimensions.append((count,stride));at+=8+count*80
    head=bytearray(64);head[:8]=b'W2SMETA1';struct.pack_into('<4I',head,8,1,64,sets,128);head[24:56]=hashlib.sha256(data).digest()
    return bytes(head)+bytes(data[:128])+b''.join(struct.pack('<II',*d) for d in dimensions)+bytes(data[at:])

def main(source,output):
    bank=Container(source,'models');output=Path(output);output.mkdir(parents=True,exist_ok=True);count=size=0
    with (output/'models.meta').open('xb') as f,(output/'models.meta.jsonl').open('x',encoding='utf-8') as ix:
        for key,row in bank.entries.items():
            b=convert(bank.get(key));f.write(bytes((-f.tell())%64));at=f.tell();f.write(b);ix.write(json.dumps(dict(key=key,offset=at,bytes=len(b),sha256=hashlib.sha256(b).hexdigest(),sourceSha256=row['sha256']),separators=(',',':'))+'\n');count+=1;size+=len(b)
    report=dict(models=count,bytes=size,completeSourceMaterialHeadersNamesAndIndices=True,oldConvertedModelRead=False);(output/'metadata-summary.json').write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(report))
if __name__=='__main__':main(*sys.argv[1:])
