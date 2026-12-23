"""Rebind immutable geometry pages to enriched source materials without remeshing."""
import hashlib,json,struct,sys,zlib
from pathlib import Path
def main(terrain,bank,output):
    terrain=Path(terrain);bank=Path(bank);output=Path(output)
    if output.exists() and any(output.iterdir()):raise ValueError('Immutable rebound page trial exists')
    output.mkdir(parents=True,exist_ok=True);(output/'pages').mkdir();old=(terrain/'materials.bank').read_bytes();new=bank.read_bytes()
    def states(b):
        if b[:8]!=b'W2MATB1\0' or struct.unpack_from('<I',b,20)[0]!=88:raise ValueError('Material envelope')
        return {struct.unpack_from('<I',b,128+i*88)[0]:b[132+i*88:148+i*88] for i in range(struct.unpack_from('<I',b,12)[0])}
    before=states(old);after=states(new)
    if any(after.get(k)!=v for k,v in before.items()) or old[24:40]!=new[24:40]:raise ValueError('Sampler/opacity/shadow state changes require a complete geometry rebuild')
    old_sha=hashlib.sha256(old).digest();new_sha=hashlib.sha256(new).digest();rows=[]
    with (output/'pages.jsonl').open('x',encoding='utf-8') as ix:
        for r in map(json.loads,(terrain/'pages.jsonl').open(encoding='utf-8')):
            p=terrain/'pages'/(str(r['sourceSection'])+'.page');b=bytearray(p.read_bytes())
            if hashlib.sha256(b).hexdigest()!=r['sha256'] or b[:8]!=b'W2GPAGE2' or bytes(b[168:200])!=old_sha:raise ValueError('Original source page fingerprint/bank mismatch')
            original_body=hashlib.sha256(b[256:]).hexdigest();b[168:200]=new_sha;struct.pack_into('<I',b,200,0);struct.pack_into('<I',b,200,zlib.crc32(b[:256])&0xffffffff)
            if hashlib.sha256(b[256:]).hexdigest()!=original_body:raise ValueError('Geometry bytes changed during material rebinding')
            dest=output/'pages'/p.name;dest.write_bytes(b);r=dict(r,sha256=hashlib.sha256(b).hexdigest(),originalGeometryBodySha256=original_body,sourceMaterialBankSha256=new_sha.hex());ix.write(json.dumps(r,separators=(',',':'))+'\n');rows.append(r)
    (output/'materials.bank').write_bytes(new);report=dict(pages=len(rows),onlyBankIdentityAndHeaderCRCChanged=True,geometryDrawLightsShadowAndClusterBytesUnchanged=True,originalMaterialBankSha256=old_sha.hex(),newMaterialBankSha256=new_sha.hex(),samplerOpacityAndShadowStateProvenEqual=True,quantization=False);(output/'rebind-summary.json').write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(report))
if __name__=='__main__':main(*sys.argv[1:])
