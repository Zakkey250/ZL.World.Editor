"""Recover UC fixture lenses and opaque architectural surfaces for an existing city generation."""
import argparse
from collections import Counter, defaultdict
from functools import lru_cache
from io import BytesIO
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image

from bundle import Reader
from terrain_compile import Container, GPU, scene
from tri_city_bay import effect_names
from tri_city_scenery import emitter_centers
from tri_city_motion import signal_faces

STREET = {"OBJ_STREETLIGHTA_01_D", "OBJ_RTSTREETLIGHT_01_D", "OBJ_STREETLAMP_01_D",
          "OBJ_STREETLAMPB_01_D", "OBJ_RTYARDPOLELIGHT_01_D", "OBJ_PCHSLIGHTS_01_D",
          "OBJ_DOCKLIGHT_01_D", "ARC_LIGHTC2PARK_01_D", "OBJ_RTTUNNELLIGHTS_01_D",
          "OBJ_TUNNELBLIGHT_01_D"}
WARNING = {"SGN_FLASHINGAMBER_ANIM001":24, "OBJ_FLASHRED_ANIM001":25}
SIGNALS = {"OBJ_TRAFFICLIGHT_01_D", "OBJ_TRAFFICLIGHT_02_D"}


def top_lenses(v, ix):
    # A single-texture post has a common atlas for pole and lantern. Isolate
    # the crown before finding components, so the stem cannot pull the lens down.
    xyz = v[:, :3].view("<f4")
    tri = ix.reshape(-1, 3)
    top = xyz[ix, 2].max()
    extent = np.ptp(xyz[ix, 2])
    selected = tri[xyz[tri, 2].min(1) >= top - min(.85, max(.14, extent * .12))]
    return emitter_centers(v, selected.ravel()) if len(selected) else []


def model_lenses(name, clusters, textures, effects):
    white, flashes, signals = [], [], []
    for m,v,ix in clusters:
        if not len(ix):
            continue
        tex = textures.get(m[4], "")
        effect = effects[m[2]]
        if tex in WARNING:
            flashes.extend((WARNING[tex],p) for p in emitter_centers(v,ix))
        if tex in SIGNALS:
            signals.extend(signal_faces(v, ix, tex))
        if tex in STREET or (("LIGHT" in name or "LAMP" in name) and
                             tex in {"ARC_PARKINGLOT_01_D", "SFX_LIGHTGLOWSA_01_D"}):
            if effect in {"mw2_illuminated","mw2_constant","mw2_tunnel_illum","mw2_car_heaven"}:
                white.extend(emitter_centers(v,ix))
            elif tex in STREET and np.ptp(v[ix,2].view("<f4")) < .5:
                white.extend(emitter_centers(v,ix))
    if not white:
        for m,v,ix in clusters:
            if len(ix) and textures.get(m[4]) in STREET and ("LAMP" in name or "LIGHT" in name):
                white.extend(top_lenses(v,ix))
    return white,flashes,signals


def generate(ir, gpu_dir, world_dir, output, report):
    gpu = GPU(gpu_dir)
    src_tex = Container(ir, "textures")
    textures = {int(t["hash"],16):t["Name"] for r in src_tex.entries.values()
                for t in [r["metadata"]["texture"]]}
    effects = effect_names()
    models = defaultdict(list)
    src_models = {r["key"]:r["metadata"]["origin"]["streamSection"]
                  for r in map(json.loads,(ir / "models.jsonl").open(encoding="utf8"))}
    for key in gpu.rows:
        models[int(key.split("/")[0],16)].append(key)
    world = Reader(world_dir)
    scene_ir = Container(ir,"scenes")
    definition = json.loads(world.read(1,"world-definition"))
    translation = np.array(definition["translation"])
    angle = np.deg2rad((definition.get("bridgeAnchor") or {}).get("yawDegrees",0.))
    rot = np.array([[np.cos(angle),-np.sin(angle),0.],[np.sin(angle),np.cos(angle),0.],[0.,0.,1.]])
    original = list(struct.iter_unpack("<3fIII3f", world.read(51,"environment/flares")[8:]))
    def spot(kind,p):
        return (kind, *np.rint(p*2).astype(int))
    known = {spot(row[4],np.array(row[:3])) for row in original}
    extra, counts = [], Counter()
    @lru_cache(maxsize=4096)
    def lenses(name,key):
        return model_lenses(name,gpu.get(key)[1],textures,effects)
    for k in scene_ir.entries:
        sc = scene(scene_ir.get(k),info_index_offset=30)
        sid = sc["section"]
        if definition.get("trialSections") is not None and sid not in definition["trialSections"]:
            continue
        for i in range(sc["instanceCount"]):
            a=sc["instances"][i*96:(i+1)*96]
            flags=struct.unpack_from("<I",a,12)[0]
            if flags & 0x3a: continue
            j=struct.unpack_from("<h",a,30)[0]
            info=sc["infos"][j*72:(j+1)*72]
            name=bytes(info[:24]).split(b"\0")[0].decode().upper()
            if name.startswith(("PA_","PAN_","PANO")) or (definition.get("bridgeAnchor") and
                    (sid,i,name)==(2007,0,"XOU_CAUSEWAYSTREETLIGHT")): continue
            keys=next((models[h] for h in struct.unpack_from("<4I",info,24) if h in models),None)
            if not keys: continue
            key=next((k for k in keys if src_models[k]==sid),keys[0])
            white,flashes,signals=lenses(name,key)
            if not (white or flashes or signals): continue
            basis=np.array([struct.unpack_from("<3f",a,off) for off in (48,64,80)])@rot.T
            if abs(np.linalg.det(basis))<1.e-7: continue
            origin=np.array(struct.unpack_from("<3f",a,32))@rot.T+translation
            def add(kind,point,normal):
                pos=point@basis+origin
                ident=spot(kind,pos)
                if ident in known: return
                known.add(ident)
                extra.append((kind,sid+definition["sectionOffset"],*pos,*normal))
                counts[(name,kind)]+=1
            for p in white: add(12,p,(0.,0.,-1.))
            # Animated native replacement props carry their own moving lens texture.
            if not (flags&0x40000000 and "SAWHORSE" in name):
                for kind,p in flashes:
                    # Some apparent three-colour heads have an actual UC animated
                    # amber face. Its two texture frames own that entire head.
                    owns_head = kind == 24 and any(
                        np.linalg.norm(center[:2]-p[:2]) < .35 and abs(center[2]-p[2]) < .85
                        for _,center,_ in signals)
                    add(26 if owns_head else kind,p,(0.,0.,1.))
            for c,p,n in signals:
                norm=n@np.linalg.inv(basis).T
                norm/=np.linalg.norm(norm)
                add(21+c,p,norm)
    # Only promote a blended facade when both texture AND all source glass
    # vertices are opaque. Alpha-test foliage and genuinely transparent glass stay separate.
    alpha=defaultdict(lambda:True)
    for key in gpu.rows:
        for m,v,ix in gpu.get(key)[1]:
            if len(ix) and effects[m[2]] in {"mw2_glass_refl","mw2_glass_no_n"}:
                alpha[m[4]] &= bool(np.all(v[ix,6]>>24==255))
    bank=world.read(11,"effective-materials")
    states={h:(usage,blend) for h,usage,blend in
            [struct.unpack_from("<3I",bank,128+i*88) for i in range(struct.unpack_from("<I",bank,12)[0])]}
    phase_textures = {}
    opaque=[]
    for row in world.assets.values():
        if row["kind"] != 32 or "ucTexture" not in row["metadata"]:
            continue
        meta=row["metadata"]
        h=int(meta["sourceTextureHash"],16)
        t=src_tex.entries[meta["ucTexture"]]["metadata"]["texture"]
        if t["Name"] in WARNING:
            phase_textures[WARNING[t["Name"]]]=h
        if states[h]!=(0,1) or not t["Name"].startswith("ARC_") or not alpha.get(int(t["hash"],16),False): continue
        img=Image.open(BytesIO(world.read(32,f"texture/{h:08x}"))).convert("RGBA")
        if img.getchannel("A").getextrema()==(255,255): opaque.append(h)
    seq_at = 128 + len(states) * 88
    clocks = {}
    for _ in range(struct.unpack_from("<I",bank,16)[0]):
        fps,clock,n = struct.unpack_from("<III",bank,seq_at)
        frames = struct.unpack_from(f"<{n}I",bank,seq_at+12)
        seq_at += 12+4*n
        for kind,h in phase_textures.items():
            if h in frames:
                clocks[kind] = dict(fps=fps,clock=clock,frames=[f"{v:08x}" for v in frames],litFrame=frames.index(h))
    if any((24 if kind==26 else kind) not in clocks for kind,*_ in extra if kind>=24):
        raise ValueError("Animated UC lens lacks its source texture clock")
    data=bytearray(struct.pack("<8s32sIIII",b"TCBLENS2",world.build,len(extra),len(opaque),
                               phase_textures.get(24,0),phase_textures.get(25,0)))
    for row in sorted(extra):data.extend(struct.pack("<II6f",*row))
    for h in sorted(opaque):data.extend(struct.pack("<I",h))
    output.write_bytes(data)
    report.write_text(json.dumps(dict(city=world.build.hex(),newLenses=dict(Counter(r[0] for r in extra)),
                                     sourceAnimation=clocks,opaqueFacades=len(opaque),originalFlares=len(original),
                                     models={f"{name}/{kind}":c for (name,kind),c in sorted(counts.items())}),
                                 indent=2), encoding="utf8")
    world.close()


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    for n in ("ir","gpu","world","output","report"):p.add_argument(n,type=Path)
    generate(**{k:v for k,v in zip(("ir","gpu_dir","world_dir","output","report"),vars(p.parse_args()).values())})
