"""Original ambient effects -> private MW collections and native placements.

The conversion reads original attributes and source records only. Compilation
of its script is a separate operation against an isolated attribute vault.
"""
from collections import Counter
import hashlib,json,math,os,re,struct,subprocess,sys
from pathlib import Path
P=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(P/'compiler/source-world'))
from source_ir import Container
import native_textures

def identity(name):
    if name.isdigit():return int(name)
    h=0xffffffff
    for c in name:h=(h*33+ord(c))&0xffffffff
    return h

def effective(rows,cls,name,seen=()):
    if (cls,name) in seen:raise ValueError('Original particle inheritance cycle')
    r=rows[cls,name];value=effective(rows,cls,r['parent'],seen+((cls,name),)) if r['parent'] else {};value.update(r['fields']);return value

def prepare(source,target,source_records,carbon_audit,mw_audit,template,output):
    output=Path(output);output.mkdir(parents=True,exist_ok=True)
    if (output/'attributes.nfsms').exists():raise ValueError('Immutable ambient trial exists')
    carbon=json.loads(Path(carbon_audit).read_bytes());mw=json.loads(Path(mw_audit).read_bytes());rows={(r['class'],r['name']):r for r in carbon['rows']};groups=json.loads((Path(source_records)/'emitter-groups.json').read_bytes());pending=[('emittergroup',n) for n in groups];closure={}
    while pending:
        cls,name=pending.pop()
        if (cls,name) in closure:continue
        if (cls,name) not in rows:raise ValueError('Original ambient dependency absent: '+cls+'/'+name)
        value=effective(rows,cls,name);closure[cls,name]=value
        for field in value.values():
            for c,n in re.findall(r'(\w+)\s*->\s*([^,\]|]+)',field):
                n=n.strip()
                if n and c in ('emittergroup','emitterdata','effects','fuelcell_effect','fuelcell_emitter','emitteruv'):pending.append((c,n))
    pattern=r'mEnum: (\w+) \| mIndex: (\d+)';mapping={};native_indices=[]
    for r in mw['rows']:
        match=re.fullmatch(pattern,r['fields'].get('Texture','')) if r['class']=='emitterdata' else None
        if match:
            key=str(identity(match[1]));index=int(match[2]);native_indices.append(index)
            # A zero enum is an absent/inherited texture. Several original
            # collections carry different unused indices; it names no image.
            if key=='0':continue
            if key in mapping and mapping[key]['index']!=index:raise ValueError('Native sprite identity conflicts')
            mapping[key]=dict(index=index,native=True)
    mapping['0']=dict(index=0,native=True)
    requested={identity(m[1]) for (cls,n),v in closure.items() for m in [re.fullmatch(pattern,v.get('Texture',''))] if m};index=max(native_indices,default=-1)+1
    for key in sorted(requested):
        if str(key) not in mapping:mapping[str(key)]=dict(index=index,native=False);index+=1
    if index>=200:raise ValueError('Native particle sprite accounting capacity')
    (output/'particle-texture-map.json').write_text(json.dumps(mapping,indent=2),encoding='utf-8');(output/'selection.json').write_text('{"assets":{}}');(output/'empty-world-audit.json').write_text('{"rows":[]}')
    env=dict(os.environ);env['W2MW_ENVIRONMENT_GROUPS']=str(Path(source_records)/'emitter-groups.json');env['W2MW_ALL_SOURCE_PROPS']='1'
    command=[sys.executable,str(P/'compiler/source-runtime/attributes_compile.py'),str(output),'--mw-audit',str(mw_audit),'--carbon-audit',str(carbon_audit),'--world-audit',str(output/'empty-world-audit.json')]
    run=subprocess.run(command,env=env,capture_output=True,text=True,timeout=90,creationflags=subprocess.CREATE_NO_WINDOW)
    (output/'attributes.stdout').write_text(run.stdout,encoding='utf-8');(output/'attributes.stderr').write_text(run.stderr,encoding='utf-8')
    if run.returncode:raise RuntimeError(run.stderr[-3000:])
    target_bank=Container(target,'textures');wanted=[f'{key:08x}' for key in sorted(requested) if key and f'{key:08x}' not in target_bank.entries];target_bank.close();(output/'texture-closure.json').write_text(json.dumps(wanted),encoding='utf-8')
    if wanted:native_textures.main(source,target,output,template,output,0,'W2CMW_V2_AMBIENT')
    result=dict(groups=len(groups),closureCollections=len(closure),requestedSpriteKeys=len(requested),additionalNativeSprites=len(wanted),spriteTableEnd=index,attributeCompile=json.loads(run.stdout),originalInputOnly=True)
    (output/'particle-prepare-summary.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result))

def placements(source_records,carbon_audit,compiled_audit,output):
    output=Path(output)
    if (output/'emitters.bin').exists():raise ValueError('Immutable converted emitters exist')
    rows={(r['class'],r['name']):r for r in json.loads(Path(carbon_audit).read_bytes())['rows']};mapped={(r['class'],r['name']):r['hash'] for r in json.loads(Path(compiled_audit).read_bytes())['rows']};seen=set();empty=Counter();out=[];duplicates=0
    records=[json.loads(s) for s in (Path(source_records)/'source-emitters.jsonl').open(encoding='utf-8')]
    for r in records:
        settings=effective(rows,'emittergroup',r['name'])
        if settings['Emitters']=='[]':empty[r['name']]+=1;continue
        raw=bytearray.fromhex(r['raw']);struct.pack_into('<I',raw,0,int(mapped['emittergroup','w2v2_env_emittergroup_'+r['name']],16))
        if struct.unpack_from('<II',raw,4)!=(0,(r['extra']<<16)|r['section']):raise ValueError('Original emitter identity')
        struct.pack_into('<H',raw,8,2600);struct.pack_into('<I',raw,12,0)
        for base in [16]+[80+48*i for i in range(r['extra'])]:
            xy=base+48 if base==16 else base+16;x,y=struct.unpack_from('<2f',raw,xy);struct.pack_into('<2f',raw,xy,x-6016,y+546)
        if bytes(raw) in seen:duplicates+=1;continue
        seen.add(bytes(raw));refs=[(c,n.strip()) for c,n in re.findall(r'(\w+)\s*->\s*([^,\]|]+)',settings['Emitters'])]
        if not refs:raise ValueError('Original emitter group references empty')
        repeat=any(effective(rows,c,n).get('IsOneShot','False')!='True' for c,n in refs);far=float(settings.get('FarClip','150'))
        if not math.isfinite(far) or not 0<far<=2000:raise ValueError('Original emitter clip bounds')
        out.append((r,raw,far,repeat))
    data=bytearray(struct.pack('<II',0x32454d57,len(out)))
    for r,raw,far,repeat in out:data.extend(struct.pack('<IIfII',r['section'],len(raw),far,r['extra'],int(repeat)));data.extend(raw)
    (output/'emitters.bin').write_bytes(data);result=dict(sourceRecords=len(records),usableRecords=len(out),emptyOriginalGroups=empty,emptyPlacements=sum(empty.values()),exactDuplicates=duplicates,triggerRecords=sum(r['extra'] for r,_,_,_ in out),oneShotPlacements=sum(not repeat for r,_,_,repeat in out),sha256=hashlib.sha256(data).hexdigest(),gameVerified=False)
    (output/'particle-placement-summary.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result))

if __name__=='__main__':globals()[sys.argv[1]](*sys.argv[2:])
