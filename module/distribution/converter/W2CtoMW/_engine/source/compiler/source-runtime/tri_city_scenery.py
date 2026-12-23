"""Undercover scenery records in the coordinate and asset namespaces of a W2C addon."""
from collections import Counter, defaultdict
from functools import lru_cache
import re
import struct

import numpy as np

from terrain_compile import Lights, scene
from native_models import descendants
from master import unique
from tri_city_motion import signal_faces

OFFSET = 32768


def grass_bc3_alpha(encoded, image):
    """Fit both BC3 alpha modes in each 4x4 block and retain the lower error."""
    alpha = np.asarray(image.getchannel("A"), dtype="i4")
    height, width = alpha.shape
    pad = np.pad(alpha, ((0, -height % 4), (0, -width % 4)), mode="edge")
    values = pad.reshape(pad.shape[0]//4,4,pad.shape[1]//4,4).transpose(0,2,1,3).reshape(-1,16)
    low, high = values.min(1), values.max(1)
    mid_low = np.where(values>0,values,255).min(1)
    mid_high = np.where(values<255,values,0).max(1)
    mid_low = np.minimum(mid_low,mid_high)
    palette8 = np.stack([high,low]+[((7-i)*high+i*low)//7 for i in range(1,7)],axis=1)
    palette6 = np.stack([mid_low,mid_high]+[((5-i)*mid_low+i*mid_high)//5 for i in range(1,5)]+
                        [np.zeros_like(low),np.full_like(low,255)],axis=1)
    def fit(palette):
        delta = values[:,:,None]-palette[:,None,:]
        codes = np.abs(delta).argmin(2)
        errors = np.take_along_axis(delta,codes[:,:,None],axis=2)[:,:,0]
        return codes,(errors**2).sum(1)
    c8,e8 = fit(palette8)
    c6,e6 = fit(palette6)
    mode = e6<e8
    codes = np.where(mode[:,None],c6,c8).astype("<u8")
    bits = np.bitwise_or.reduce(codes << (3*np.arange(16,dtype="<u8")),axis=1)
    payload = bytearray(encoded)
    blocks = np.frombuffer(payload,dtype="u1",offset=128).reshape(-1,16)
    blocks[:,0] = np.where(mode,mid_low,high)
    blocks[:,1] = np.where(mode,mid_high,low)
    blocks[:,2:8] = bits.view("u1").reshape(-1,8)[:,:6]
    return payload


def visibility(data, translation, rotation):
    polygons = unique(data, 0x34152)
    memberships = unique(data, 0x34153)
    groups = {}
    at = 0
    while at < len(memberships):
        sid, _, capacity, count = struct.unpack_from("<4H", memberships, at + 12)
        end = at + 24 + 2 * capacity
        if sid in groups or not 0 < count <= capacity or end > len(memberships):
            raise ValueError("Invalid UC visibility membership record")
        ids = struct.unpack_from(f"<{count}H", memberships, at + 20)
        if max(ids) >= OFFSET:
            raise ValueError("UC visibility namespace overflow")
        groups[sid] = set(ids)
        at = end
    result = []
    at = 0
    while at < len(polygons):
        sid, count, _, near, far = struct.unpack_from("<HBBHH", polygons, at + 8)
        end = at + 48 + 8 * count
        if not 3 <= count <= 128 or end > len(polygons):
            raise ValueError("Invalid UC visibility polygon")
        xy = np.frombuffer(polygons[at+48:end], "<f4").reshape(-1, 2)
        at = end
        if sid not in groups:
            continue
        if rotation is not None:
            xy = xy @ rotation[:2,:2].T
        xy = xy + translation[:2]
        if not np.isfinite(xy).all():
            raise ValueError("Invalid UC polygon coordinates")
        members = {sid} | groups[sid] | groups.get(near, set()) | groups.get(far, set())
        result.append(dict(section=OFFSET+sid, polygon=xy.tolist(), visible=sorted(OFFSET+i for i in members)))
    return result


# MW native rigid bodies with matching object functions. Select the closest
# root model dimensions within each family, retaining the UC spawn orientation.
FAMILIES = (
    ("pylon|trafficcone", "cone"), ("barricadeplastic|plasticwbarrier|constructionbarrier", "sawhorse"),
    ("yellowwaterbarrel", "crsh_barrel"), ("sawhorse", "sawhorse"), ("oildrum", "oil_drum"),
    ("parkbench", "bench"), ("woodenfence", "wood_slat_fence"), ("enterfence|metalfence|chainlinkfence", "chlink_fnc"),
    ("busshelter", "busstopsmack"), ("newspaperbox", "news_box"), ("portapotty", "potty"),
    ("garbagebin", "garbg_can"), ("recyclingbin", "recyc_bin"), ("parkingmeter", "parking_mtr"),
    ("dumpster", "dumpster"), ("firehydrant", "firehydrant"), ("garbagebag", "garbg_bag"),
    ("chainlinkgate", "metal_gate"), ("cafechair", "chair"), ("cardboardbox", "cardboard_box"),
    ("crate", "crate"), ("telephone", "payphone"), ("vending", "vend_mach"),
    (r"speed[0-9]|bussign|stopsign|construction\s*sign", "signpost"), ("picnictable", "pic_table"),
    ("shoppingcart", "shopping_cart"), ("wheelbarrow", "wheelbarrow"), ("bicycle", "bicycle"),
)


def templates(base):
    params = base.read(61, "native/prop-parameters")
    names = {struct.unpack_from("<I",params,i)[0]:params[i+4:i+68].split(b"\0")[0].decode().removeprefix("w2v2_p1_")
             for i in range(8,len(params),68)}
    trees = base.read(61, "native/prop-hierarchies")
    roots = {}
    at = 8
    while at < len(trees):
        asset, size, root = struct.unpack_from("<3I", trees, at)
        roots[asset] = root
        at += 8 + size
    models = base.read(61, "native/prop-models")
    dimensions = {}
    for tag, _, start, end in descendants(models, 0, len(models)):
        if tag != 0x134011:
            continue
        p = (start + 15) & ~15
        lo, hi = (np.array(struct.unpack_from("<3f",models,p+i)) for i in (32,48))
        label = models[p+160:end].split(b"\0",1)[0].decode("ascii")
        dimensions[struct.unpack_from("<I",models,p+16)[0]] = (label, lo, hi)
    catalog = base.read(61, "native/prop-placements")
    seen, by_family, by_model = set(), defaultdict(list), {}
    for i in range((len(catalog)-8)//64):
        asset = struct.unpack_from("<I",catalog,8+64*i+32)[0]
        if asset in seen:
            continue
        seen.add(asset)
        root = roots[asset]
        by_model[root ^ 0x6af72c91] = i
        if root in dimensions:
            by_family[names[asset]].append((i, *dimensions[root]))
    return by_family, by_model


def fixture_model(name):
    return (("LIGHT" in name or "LAMP" in name) and
            not any(word in name for word in ("TRAFFIC", "CLAMP", "HEADLIGHT", "TAILLIGHT")))


def emitter_centers(vertices, indices):
    # Join lens triangles sharing physical positions, including split UV seams.
    xyz, remap = np.unique(np.round(vertices[:,:3].view("<f4"),3),axis=0,return_inverse=True)
    parents = list(range(len(xyz)))
    def root(i):
        while i != parents[i]:
            parents[i] = parents[parents[i]]
            i = parents[i]
        return i
    used = set()
    for a,b,c in remap[indices].reshape(-1,3):
        r = root(a)
        parents[root(b)] = r
        parents[root(c)] = r
        used.update((a,b,c))
    sets = defaultdict(list)
    for i in sorted(used):
        sets[root(i)].append(i)
    centers = []
    for indices in sets.values():
        points = xyz[indices]
        if np.ptp(points,axis=0).max() > 5:
            continue
        p = (points.min(0)+points.max(0))*.5
        if all(np.linalg.norm(q-p) > .65 for q in centers):
            centers.append(p)
    return centers


class SceneryLights(Lights):
    def __init__(self, positions, offset):
        self.offset = offset
        self.grid = defaultdict(list)
        self.rows = []
        self.light_bytes = bytearray(struct.pack("<II",0x324c4d57,len(positions)))
        self.flare_bytes = bytearray(struct.pack("<II",0x32464d57,len(positions)))
        for i,(pos,sid) in enumerate(positions):
            self.rows.append(dict(position=pos,range=25.,flags=1))
            self.grid[tuple(np.floor(pos[:2]/64).astype(int))].append(i)
            self.light_bytes.extend(struct.pack("<11fI2fI",*pos,.902,.722,.439,1.,25.,0,0,-1,1,1.,-1.,0))
            self.flare_bytes.extend(struct.pack("<3fIII3f",*pos,0,12,sid+OFFSET,0,0,-1))

    def indices(self, lo, hi):
        result = super().indices(lo,hi)
        return tuple(i+self.offset if i!=0xffffffff else i for i in result)


def read_scenery(systems, scenes, gpu, effects, translate, rotation, base, sections, signal_atlases=None):
    families, hashes = {}, {}
    if rotation is None and base.contains(61, "native/prop-parameters"):
        families, hashes = templates(base)
    variants = defaultdict(list)
    for key,row in gpu.rows.items():
        variants[int(key.split("/")[0],16)].append(key)
    @lru_cache(maxsize=2048)
    def lens(key):
        return [p for material,v,ix in gpu.get(key)[1] if effects[material[2]]=="mw2_illuminated"
                for p in emitter_centers(v,ix)]
    @lru_cache(maxsize=512)
    def signals(key):
        clusters = gpu.get(key)[1]
        return [face for material,v,ix in clusters if material[4] in signal_atlases
                for face in signal_faces(v, ix, signal_atlases[material[4]])]
    spawns = {}
    for key,row in systems.entries.items():
        kind = row["metadata"]["origin"]["chunk"]
        if kind == "80034150":
            zones = visibility(systems.get(key), translate, rotation)
        if kind == "00034027":
            raw = systems.get(key)
            sid,n = struct.unpack_from("<HH",raw,16)
            if sid in spawns or len(raw)!=24+n*80:
                raise ValueError("UC prop section extent")
            spawns[sid] = raw
    native, positions, source_ids, remaining = [], {}, set(), Counter()
    signal_rows = {}
    skins, skin_models = [], {}
    for key,row in scenes.entries.items():
        sid = row["metadata"]["SectionNumber"]
        if sections is not None and sid not in sections:
            continue
        s = scene(scenes.get(key),info_index_offset=30)
        seq = 0
        for i in range(s["instanceCount"]):
            a = s["instances"][96*i:96*(i+1)]
            flags = struct.unpack_from("<I",a,12)[0]
            ii = struct.unpack_from("<h",a,30)[0]
            info = s["infos"][ii*72:(ii+1)*72]
            name = bytes(info[:24]).split(b"\0")[0].decode().upper()
            dynamic = bool(flags & 0x40000000)
            is_signal = bool(signal_atlases and ("TRAFFICLIGHT" in name or "TRAFFICSIGNAL" in name))
            if not dynamic and not fixture_model(name) and not is_signal:
                continue
            record = None
            if dynamic:
                record = spawns[sid][24+seq*80:104+seq*80]
                seq += 1
            if flags & 0x3a:
                continue
            pos = np.asarray(struct.unpack_from("<3f",a,32))
            lods = struct.unpack_from("<4I",info,24)
            options = next((variants[h] for h in lods if h in variants), [])
            if not options:
                continue
            model = next((k for k in options if gpu.rows[k]["metadata"]["origin"]["streamSection"]==sid),options[0]) if "origin" in gpu.rows[options[0]]["metadata"] else options[0]
            if fixture_model(name):
                matrix = np.array([struct.unpack_from("<3f",a,j) for j in (48,64,80)])
                for point in lens(model):
                    p = point@matrix + pos
                    if rotation is not None:
                        p = p@rotation.T
                    p = p + translate
                    positions.setdefault(tuple(np.rint(p*2).astype(int)),(p,sid))
            if is_signal:
                basis = np.array([struct.unpack_from("<3f",a,j) for j in (48,64,80)])
                for color, point, normal in signals(model):
                    p = point @ basis + pos
                    direction = normal @ np.linalg.inv(basis).T
                    if rotation is not None:
                        p, direction = p @ rotation.T, direction @ rotation.T
                    p += translate
                    direction /= np.linalg.norm(direction)
                    tint = (0xff2020ff, 0xff18bbff, 0xff55ff28)[color]
                    signal_rows[(color,*np.round(p,2))] = struct.pack(
                        "<3fIII3f",*p,tint,21+color,sid+OFFSET,*direction)
            if record is None:
                continue
            if rotation is not None:
                remaining[name] += 1
                continue
            pose = list(struct.unpack_from("<7f",record))
            if np.linalg.norm(pos-np.array([pose[6],-pose[4],pose[5]])) > 1:
                raise ValueError("UC prop spawner differs from its scene instance")
            norm = np.linalg.norm(pose[:4])
            if not np.isfinite(norm) or abs(norm-1)>.01:
                remaining[name]+=1
                continue
            pose[:4] = np.asarray(pose[:4])/norm
            template = next((hashes[h] for h in lods if h in hashes),None)
            if template is None:
                family = next((f for pattern,f in FAMILIES if re.search(pattern,name.lower())),None)
                candidates = families.get(family,())
                if not candidates:
                    remaining[name]+=1
                    continue
                bounds = np.concatenate([v[:,:3].view("<f4") for _,v,_ in gpu.get(model)[1]])
                size = np.maximum(np.ptp(bounds,axis=0),.05)
                target_name = None
                if "BUSSHELTER" in name:
                    target_name = "XOS_BUSSHELTERMUSCLE_1B_00"
                elif "CONSTRUCTIONSIGN" in name:
                    target_name = "XSS_FLAGMANA_1B_00"
                elif "BARRICADEPLASTIC" in name or "PLASTICWBARRIER" in name:
                    target_name = "XOS_ROADSIGNA_1B_00"
                elif "CONSTRUCTIONBARRIER" in name:
                    target_name = "XOS_SAWHORSEHAZZARDA_1B_00"
                if target_name:
                    template, _, lo, hi = next(t for t in candidates if t[1]==target_name)
                    # The UC plastic barrier's pivot is at one end. Align the
                    # replacement footprint and feet before rotating into place.
                    uc_anchor=(bounds.min(0)+bounds.max(0))*.5
                    uc_anchor[2]=bounds[:,2].min()
                    mw_anchor=(lo+hi)*.5
                    mw_anchor[2]=lo[2]
                    basis=np.array([struct.unpack_from("<3f",a,j) for j in (48,64,80)])
                    dx,dy,dz=(uc_anchor-mw_anchor) @ basis
                    pose[4]-=dy
                    pose[5]+=dz
                    pose[6]+=dx
                else:
                    template = min(candidates,key=lambda t:np.linalg.norm(
                        np.log(np.sort(np.maximum(t[3]-t[2],.05))/np.sort(size))))[0]
            pose[4] -= translate[1]
            pose[5] += translate[2]
            pose[6] += translate[0]
            if any(x in name for x in ("BUSSHELTER","CONSTRUCTIONSIGN","BARRICADEPLASTIC","PLASTICWBARRIER","CONSTRUCTIONBARRIER","SAWHORSE")):
                # Keep the UC body and pivot. The registered MW template supplies contact.
                model_id = int(model.split("/")[0],16)
                transform = np.eye(4,dtype="<f4")
                transform[:3,:3] = [struct.unpack_from("<3f",a,j) for j in (48,64,80)]
                transform[3,:3] = pos + translate
                skins.append(struct.pack("<II",len(native),model_id)+transform.tobytes())
                skin_models[model_id] = model
            native.append(struct.pack("<I7f",template,*pose))
            source_ids.add((sid,i))
        if seq and 24+80*seq!=len(spawns[sid]):
            raise ValueError("UC prop/scene count differs")
    offset = struct.unpack_from("<I",base.read(51,"environment/lights"),4)[0]
    lights = SceneryLights(positions.values(),offset)
    lights.flare_bytes.extend(b"".join(signal_rows.values()))
    struct.pack_into("<I",lights.flare_bytes,4,len(positions)+len(signal_rows))
    return zones,lights,source_ids,struct.pack("<2I",0x50554354,len(native))+b"".join(native),remaining,skins,skin_models
