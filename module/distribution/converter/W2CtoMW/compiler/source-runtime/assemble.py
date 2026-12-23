"""Four physical world files containing all highest-quality source assets.

Draft generations retain explicit unconverted-system/source-gap ledgers and
cannot be promoted to the game until the native runtime closure gate passes.
"""
from collections import Counter
import hashlib,json,struct,sys,time
from pathlib import Path
P=Path(__file__).resolve().parents[2];sys.path.insert(0,str(P/'compiler/source-world'))
from source_ir import Container
from bundle import Writer,Reader,Slice,canonical

def digest(path):
    with Path(path).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()

def main(source,work,original,output):
    source=Path(source);work=Path(work);original=Path(original);output=Path(output);start=time.monotonic();summary=json.loads((source/'import-summary.json').read_text());ledger=json.loads((P/'evidence/source-world-20261110/original-package-ledger.json').read_text())
    manifest=dict(quality='X360',coordinateRevision=1,files=[dict(role=r['role'],path='original/'+r['role'],bytes=r['bytes'],sha256=r['sha256']) for r in summary['sourceRows']])
    selected=[]
    for r in ledger['files']:
        if r['path'].startswith(('STREAML5RA_NORMAL/','STREAML5RA_WORLD/')):continue
        selected.append(r)
        if r['path'].startswith('STREAML5RA_X360/') or r['path'].startswith(('VLT_FILES/','END_FILES/TRACKMAPS/')):manifest['files'].append(dict(role='w2c-package',path=r['path'],bytes=r['bytes'],sha256=r['sha256']))
    compiler_files=[]
    for folder in ('compiler/source-runtime','runtime/source-format'):
        for p in sorted((P/folder).glob('*')):
            if p.is_file() and p.suffix in ('.py','.h'):compiler_files.append(dict(path=p.relative_to(P).as_posix(),sha256=digest(p)))
    # A pinned local trial is distinct from full asset/game acceptance. In
    # particular original trigger/sequencer adapters and V7 remain gated.
    # Native fallbacks were independently compared with the pristine MW base;
    # their source is separate from X360 world quality and explicitly pinned.
    for r in json.loads((work/'native-full-pristine-360/import-summary.json').read_bytes())['sources']:
        manifest['files'].append(dict(role=r['role'],path='native-original/'+Path(r['path']).name,bytes=r['bytes'],sha256=r['sha256']))
    for p in sorted((work/'attributes-360/input-vault').iterdir()):
        if p.is_file():manifest['files'].append(dict(role='isolated-mw-vault-baseline',path='native-vault-baseline/'+p.name,bytes=p.stat().st_size,sha256=digest(p)))
    for r in json.loads((work/'render-masks-360/import-summary.json').read_bytes())['sources']:
        manifest['files'].append(dict(role=r['role'],path='renderer-original/'+Path(r['path']).name,bytes=r['bytes'],sha256=r['sha256']))
    authored=next(r for r in json.loads((work/'target-base-r2/import-summary.json').read_bytes())['sources'] if r['role']=='mw-master')
    manifest['files'].append(dict(role='target-event-authoring',path='authored-target/TRACKS/L2RA.BUN',bytes=authored['bytes'],sha256=authored['sha256']))
    compiler=hashlib.sha256(canonical(compiler_files)).hexdigest();world=dict(schema=1,quality='X360',coordinateRevision=1,mapAuthority='Original W2C full-world map',worldAndRadarShareMap=True,gameNativeClosureComplete=False,runtimeTrialReady=True,scope='pinned local source runtime trial; trigger/sequencer and native HUD map acceptance pending',compatibilityPhase='V7 final')
    writer=Writer(output,manifest,compiler,world);counts=Counter()
    def add(kind,key,data,meta=None,**kw):
        writer.add(kind,key,data,meta,**kw);counts[str(kind)]+=1
    add(1,'world-definition',canonical(world),dict(schema=1,runtimeReady=False),role=3)
    add(97,'compiler-provenance',canonical(compiler_files),dict(schema=1),role=3)
    gpu_rows=[json.loads(s) for s in (work/'models-360-r3/models.gpu.jsonl').open(encoding='utf-8')];meta_rows=[json.loads(s) for s in (work/'model-metadata-360/models.meta.jsonl').open(encoding='utf-8')];meta_file=work/'model-metadata-360/models.meta';mapping={};shards=[];first=0;at=0
    for row in meta_rows:
        if row['offset']+row['bytes']-at>32*1024**2 and row['offset']>at:
            shards.append((at,row['offset']-at));at=row['offset']
        mapping[row['key']]=dict(shard=len(shards),offset=row['offset']-at,bytes=row['bytes'],sha256=row['sha256'],sourceSha256=row['sourceSha256'])
    shards.append((at,meta_file.stat().st_size-at))
    for i,(offset,n) in enumerate(shards):add(25,f'model-metadata-bank/{i}',Slice(meta_file,offset,n),dict(schema=1,encoding='source-materials-indices-companion-bank'),role=3)
    add(26,'model-metadata-index',canonical(mapping),dict(schema=1,models=len(mapping)),role=3,dependencies=[(1,25,f'model-metadata-bank/{i}') for i in range(len(shards))])
    for row in gpu_rows:
        key=row['key'];meta=dict(row['metadata'],schema=1,encoding='40B-IB16-original-model',companion=mapping[key]);shard=mapping[key]['shard'];add(22,'model/'+key,Slice(work/'models-360-r3/models.gpu',row['offset'],row['bytes'],row['sha256']),meta,dependencies=[(1,25,f'model-metadata-bank/{shard}')],count=meta['clusters'],stride=40)
    print(json.dumps(dict(phase='four-file-models',assets=sum(counts.values()))),flush=True)
    for row in map(json.loads,(work/'terrain-shaded-360/pages.jsonl').open(encoding='utf-8')):
        sid=row['sourceSection'];path=work/'terrain-shaded-360/pages'/(str(sid)+'.page');add(21,'section/'+str(sid),Slice(path,0,path.stat().st_size,row['sha256']),dict(row,schema=1,encoding='40B-IB16-paged-r1'),dependencies=[(1,11,'effective-materials')],count=row['clusters'],stride=40)
    bank=work/'terrain-shaded-360/materials.bank';add(11,'effective-materials',Slice(bank,0,bank.stat().st_size),dict(schema=1,encoding='original-source-effective-materials'),role=3)
    for name,kind in [('scenes',23),('textures',32),('systems',50),('lights',52)]:
        c=Container(source,name,'textures-verified' if name=='textures' else None)
        for key,row in c.entries.items():
            meta=dict(schema=1,source=row['metadata'],sourceIRSha256=row['sha256'],nativeAdapterReady=name=='textures')
            if name=='textures':meta['sourceTextureHash']=key.split('/')[0];meta['variant']='/' in key
            add(kind,name+'/'+key,Slice(c.path,row['offset'],row['bytes'],row['sha256']),meta,role=2 if name=='textures' else 3)
        c.close()
    masks=Container(work/'render-masks-360','textures')
    for key,row in masks.entries.items():add(32,'renderer-mask/'+key,Slice(masks.path,row['offset'],row['bytes'],row['sha256']),dict(schema=1,source=row['metadata'],sourceTextureHash=key,variant=False,sourceIRSha256=row['sha256'],authority='Original SunSet renderer mask; original W2C textures take precedence'),role=2)
    masks.close()
    # Native target event authoring is rebuilt around pristine MW models.
    # Its two DDS images are explicit renderer dependencies, independent of
    # W2C's highest-quality canonical texture identities.
    barriers=json.loads((work/'barriers-360/barrier-summary.json').read_bytes())
    for r in barriers['textures']:
        path=work/'barriers-360'/(r['alias']+'.dds');add(32,'native-barrier-texture/'+r['alias'],Slice(path,0,path.stat().st_size,r['sha256']),dict(schema=1,sourceTextureHash=r['alias'],variant=False,sourceIRSha256=r['sha256'],source=r['source'],originalNativeTextureHash=r['sourceKey']),role=2)
    for key,name in [('barrier-meshes','barrier-meshes.bin'),('barrier-groups','barrier-groups.bin'),('barrier-reverse-vertices','barrier-reverse-vertices.bin'),('barrier-materials','materials.json')]:
        path=work/'barriers-360'/name;add(61,'native/'+key,Slice(path,0,path.stat().st_size),dict(schema=1,nativeAdapterReady=True,authoredTargetMasterSha256=barriers['authoredMasterSha256']),role=3)
    for name,source_class in [('weather-zones.bin','weather-zones'),('lights.bin','lights')]:
        path=work/'environment-360'/name;add(51,'environment/'+source_class,Slice(path,0,path.stat().st_size),dict(schema=1,sourceClass=source_class,nativeAdapterReady=True),role=3)
    for key,name in [('visibility','visibility.json'),('flares','flares.bin'),('motions','world-animations.bin')]:
        path=work/'scene-systems-360'/name;add(51,'environment/'+key,Slice(path,0,path.stat().st_size),dict(schema=1,sourceClass=key,nativeAdapterReady=True),role=3)
    path=work/'particles-native-360/emitters.bin';add(51,'environment/emitters',Slice(path,0,path.stat().st_size),dict(schema=1,nativeAdapterReady=True),role=3)
    for key in ('regions','police-roads'):
        path=work/'regions-360'/(key+'.bin');add(51,'environment/'+key,Slice(path,0,path.stat().st_size),dict(schema=1,nativeAdapterReady=True),role=3)
    for key,sub in [('prop-placements','props-360-r3/catalog.bin'),('prop-hierarchies','props-360-r3/hierarchies.bin'),('prop-parameters','props-360-r3/parameters.bin'),('prop-convex','props-360-r3/collision.bun'),('prop-models','native-models-360-r2/models.bun'),('prop-textures','native-textures-360/textures.bin'),('ambient-textures','particles-native-360/textures.bin'),('original-map-textures','world-map-360/textures.bin'),('original-map-aliases','world-map-360/map-aliases.json')]:
        path=work/sub;add(61,'native/'+key,Slice(path,0,path.stat().st_size),dict(schema=1,nativeAdapterReady=True,encoding=path.suffix),role=3)
    for name in ('attributes.bin','fe_attrib.bin','gameplay.bin','gameplay.lzc'):
        path=work/'attributes-closure-360/vault/main'/name;add(62,'native-vault/'+name,Slice(path,0,path.stat().st_size),dict(schema=1,namespace='w2v2_',isolatedVaultOnly=True),role=3)
    for key,sub in [('sequences','sequences-360/sequences.bun'),('sequence-routes','sequences-360/routes.json'),('cameras','cameras-360/carbon-moment-cameras.bun'),('camera-markers','cameras-360/carbon-moment-markers.bin')]:
        path=work/sub;add(61,'native/'+key,Slice(path,0,path.stat().st_size),dict(schema=1,nativeAdapterReady=True,namespace='w2v2_',originalSource=True),role=3)
    path=work/'native-core-r2-360/pursuit-markers.bin';add(61,'native/pursuit-markers',Slice(path,0,path.stat().st_size),dict(schema=1,nativeAdapterReady=True,originalSource=True),role=3)
    for key,name in [('utility-models','models.bun'),('utility-textures','textures.bin')]:
        path=work/'native-utilities-360'/name;add(61,'native/'+key,Slice(path,0,path.stat().st_size),dict(schema=1,nativeAdapterReady=True,originalSource=True,originalMW=True),role=3)
    path=work/'native-utilities-360/build-report.json';add(99,'audit/pristine-native-utilities',Slice(path,0,path.stat().st_size),dict(schema=1,gameAcceptance=False),role=3)
    core=json.loads((work/'native-core-r2-360/build-report.json').read_bytes())
    for row in core['files']:
        if row['path']=='pursuit-markers.bin':continue
        path=work/'native-core-r2-360'/row['path'];size=row['bytes'];payload_sha=row['sha256']
        if row['path']=='GLOBAL/InGameA.bun':
            sky=json.loads((work/'native-sky-r3-360/build-report.json').read_bytes());path=work/'native-sky-r3-360/InGameA.bun';size=sky['outputBytes'];payload_sha=sky['outputSha256']
        add(63,'native-core/'+row['path'],Slice(path,0,size,payload_sha),dict(schema=1,targetPath=row['path'],requiresPristineMWStream=True,nativeAdapterReady=True),role=3)
    path=work/'native-core-r2-360/build-report.json';add(99,'audit/native-core-provenance',Slice(path,0,path.stat().st_size),dict(schema=1,gameAcceptance=False),role=3)
    path=work/'native-sky-r3-360/build-report.json';add(99,'audit/pristine-native-sky',Slice(path,0,path.stat().st_size),dict(schema=1,originalNativeBankByteExact=True),role=3)
    for name,sub in [('sequence-source-gaps','sequences-360/build-report.json'),('camera-source-and-errors','cameras-360/moment-build-report.json')]:
        path=work/sub;add(99,'audit/'+name,Slice(path,0,path.stat().st_size),dict(schema=1,gameAcceptance=False),role=3)
    collision=work/'systems-360/collision.wmc';magic,version,triangles,nodes,surfaces=struct.unpack('<5I',collision.open('rb').read(20));add(60,'collision',Slice(collision,0,collision.stat().st_size),dict(schema=1,encoding='wmc1',triangleCount=triangles,nodeCount=nodes,surfaceCount=surfaces),role=3,count=triangles,stride=44)
    map_file=original/'END_FILES/TRACKMAPS/CONTOUR_TRACKMAP_2048.DDS';add(70,'world-and-radar-map',Slice(map_file,0,map_file.stat().st_size,'ff1aea750de167ee8f8d1ad47bd904268d22cd7ef75a7d64885764392aaa8fc7'),dict(schema=1,authority='Original W2C world map',roles=['world','radar']),role=3)
    calibration=P/'evidence/source-world-20261110/original-map-calibration.json';add(71,'world-and-radar-calibration',Slice(calibration,0,calibration.stat().st_size),dict(schema=1,gameAccepted=False),role=3)
    for r in selected:
        if r['path'].startswith('VLT_FILES/') or r['path'].endswith(('.moo','.pdb')):
            path=original/r['path'];add(98,'original-sidecar/'+r['path'],Slice(path,0,r['bytes'],r['sha256']),dict(schema=1,originalDisposition=r['disposition'],nativeAdapterReady=False),role=3)
    for name,sub in [('terrain-source-gaps','terrain-360/terrain-summary.json'),('prop-source-join','systems-360/prop-source-join-summary.json'),('original-wall-material-adapters','systems-360/collision.json')]:
        path=work/sub;add(99,'audit/'+name,Slice(path,0,path.stat().st_size),dict(schema=1,acceptanceGate=False),role=3)
    available={int(r['key'],16) for path in (source/'textures-verified.jsonl',work/'render-masks-360/textures.jsonl') for r in map(json.loads,path.open(encoding='utf-8')) if '/' not in r['key']};needed=Counter(h for r in map(json.loads,(work/'terrain-shaded-360/pages.jsonl').open(encoding='utf-8')) for h in r['textures']);original_gaps=json.loads((P/'evidence/source-world-20261110/source-closure.json').read_bytes())['missingTextureUses'];gaps=[]
    for h,n in sorted(needed.items()):
        if not h or h in available:continue
        key=f'{h:08x}'
        if key not in original_gaps:raise ValueError('New conversion texture loss: '+key)
        gaps.append(dict(hash=key,pages=n,reason='Image absent from original W2C/Carbon inputs and pristine MW fallback bank',disposition='Quarantine only draws requiring the absent original; never stall unrelated section',sourceModels=original_gaps[key]))
    add(99,'audit/original-unavailable-runtime-textures',canonical(gaps),dict(schema=1,originalAbsence=True,notConversionLoss=True),role=3)
    result=writer.finish();reader=Reader(output)
    if len(reader.assets)!=sum(counts.values()):raise ValueError('Full source assembly count mismatch')
    reader.close();result.update(kindCounts=dict(counts),quality='X360',fourFiles=True,originalModels=len(gpu_rows),sourceNativeReady=False,allAssetsFunctionalGameAcceptance=False,seconds=time.monotonic()-start)
    (P/'evidence/full-source-360-20261110'/(output.name+'-assembly.json')).write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result),flush=True)
if __name__=='__main__':main(*sys.argv[1:])
