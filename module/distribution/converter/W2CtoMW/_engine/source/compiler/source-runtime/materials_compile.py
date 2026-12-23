"""Source sampler/UV/frame state plus the retained supported render policy."""
import hashlib,json,re,struct,sys
from pathlib import Path
import yaml
P=Path(__file__).resolve().parents[1];sys.path.insert(0,str(P/'source-world'))
from source_ir import Container

def name_hash(value):
    if isinstance(value,int):return value
    if value.startswith('0x'):return int(value,16)
    h=0xffffffff
    for c in value.encode('ascii'):h=(h*33+c)&0xffffffff
    return h
def main(source,scene_systems,policy_path,window_header,output,supplement=None):
    output=Path(output);output.mkdir(parents=True,exist_ok=True)
    if (output/'effective-materials.bank').exists():raise ValueError('Immutable materials trial exists')
    bank=Container(source,'textures','textures-verified');textures={int(key,16):row['metadata']['texture'] for key,row in bank.entries.items() if '/' not in key};by_name={t['Name']:h for h,t in textures.items()};animations=json.loads((Path(scene_systems)/'texture-animations.json').read_text());rules={};missing=[]
    supplement_count=0
    if supplement:
        extra=Container(supplement,'textures')
        for key,row in extra.entries.items():
            h=int(key,16)
            if h in textures:raise ValueError('Supplement must not replace highest-quality original W2C texture')
            textures[h]=row['metadata']['texture'];by_name[textures[h]['Name']]=h;supplement_count+=1
    preset=Path(policy_path);source_rules=yaml.safe_load(preset.read_text())['Textures']
    for r in source_rules:
        h=name_hash(r['Name']);mask=name_hash(r['Mask']) if r.get('Mask') else 0
        if h not in textures:continue
        if mask and mask not in textures:missing.append(dict(texture=f'{h:08x}',mask=f'{mask:08x}',reason='External render-policy mask absent from original W2C/Carbon source inputs'));continue
        rules[h]=dict(mask=mask,rgb=r['Color'],brightness=r['Brightness'],prelit=int(r.get('Prelit',True)),always=int(r.get('AlwaysOn',True)),vertexColor=int(r.get('UseVertexColor',True)),origin='retained SunSet render policy')
    frame_hashes={int(h,16) for a in animations for h in a['frames']}
    for h,t in textures.items():
        name=t['Name'];mask=by_name.get(name[:-2]+'_E',0) if name.endswith('_D') else 0
        if h not in rules and mask:rules[h]=dict(mask=mask,rgb=[1,1,1],brightness=2,prelit=0,always=0,vertexColor=0,origin='paired original _D/_E source textures')
        if h not in rules and (h in frame_hashes or any(s in name for s in ('NEON','FLARE','BLINK','LED'))):rules[h]=dict(mask=0,rgb=[1,1,1],brightness=1.5,prelit=1,always=1,vertexColor=0,origin='retained source sign/flare renderer policy')
    windows=[]
    for value in re.findall(r'0x([0-9A-F]{8})',Path(window_header).read_text()):
        h=int(value,16)
        if h not in textures:continue
        t=textures[h]
        if t['AlphaBlendType'] not in (1,2):raise ValueError('Window renderer policy conflicts with original opacity')
        windows.append(h)
        if h not in rules:rules[h]=dict(mask=0,rgb=[1,1,1],brightness=1.5,prelit=1,always=0,vertexColor=0,origin='retained transparent window layer policy')
    payload=bytearray(128);payload[:8]=b'W2MATB1\0';struct.pack_into('<4I',payload,8,1,len(textures),len(animations),88);struct.pack_into('<4I',payload,24,0,0,1,3);struct.pack_into('<3f',payload,76,1,1,1)
    for h,t in sorted(textures.items()):
        r=rules.get(h,dict(mask=0,rgb=[1,1,1],brightness=0,prelit=0,always=0,vertexColor=0));payload.extend(struct.pack('<5I',h,t['AlphaUsageType'],t['AlphaBlendType'],t['RenderFlags'],t['TilableUV']));payload.extend(struct.pack('<8iI4f3i',t['ScrollType'],t['ScrollTimeStep'],t['ScrollSpeedS'],t['ScrollSpeedT'],t['OffsetS'],t['OffsetT'],t['ScaleS'],t['ScaleT'],r['mask'],*r['rgb'],r['brightness'],r['prelit'],r['always'],r['vertexColor']));payload.extend(struct.pack('<I',int(h in windows)))
    for a in animations:
        if a['missingOriginalFrames']:raise ValueError('Original texture frame closure incomplete')
        payload.extend(struct.pack('<3I',a['fps'],a['base'],a['count']));payload.extend(b''.join(struct.pack('<I',int(h,16)) for h in a['frames']))
    (output/'effective-materials.bank').write_bytes(payload);(output/'material-render-policy.json').write_text(json.dumps({f'{h:08x}':r for h,r in rules.items()},indent=2),encoding='utf-8');(output/'external-policy-missing-masks.json').write_text(json.dumps(missing,indent=2),encoding='utf-8')
    report=dict(materials=len(textures),originalRendererMaskSupplement=supplement_count,sourceTextureAnimations=len(animations),sourceTextureFrames=sum(a['count'] for a in animations),emissiveRules=len(rules),nightWindowLayers=len(windows),externalPolicyMissingMasks=len(missing),sourceSamplerAndUvFieldsPreserved=True,renderPolicyPath=str(preset),renderPolicySha256=hashlib.sha256(preset.read_bytes()).hexdigest(),privateWindowPolicySha256=hashlib.sha256(Path(window_header).read_bytes()).hexdigest(),bankSha256=hashlib.sha256(payload).hexdigest(),gameAccepted=False);(output/'materials-summary.json').write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(report))
if __name__=='__main__':main(*sys.argv[1:])
