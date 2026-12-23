"""Bake original KANTO look development into derived MapNG tiles and a DDS catalogue."""
import argparse
import base64
from collections import Counter
from copy import copy
import hashlib
import io
import json
from pathlib import Path
import re
import struct
from zipfile import ZIP_DEFLATED, ZipFile

import numpy as np
from PIL import Image, ImageDraw, ImageFilter


ROAD = {"alley", "asphalt", "lane", "lot", "stall"}
PAINT = {"crosswalk", "lanemark", "lanemark2", "lines", "zebra"}
PAVING = {"pave_block", "pave_ginza", "pave_grey", "pave_plaza", "pave_prom", "pave_stone", "tactile"}
CONCRETE = {"concrete", "concrete_plain", "soundwall", "trench", "tunwall", "k_panel", "stone_block", "stone_block@s"}
METAL = {"guard", "rail2", "fence"}
STREET_FRONT = {"base0", "base1", "st0"}
LEAF = {"leaf_a", "leaf_b", "leaf_c", "leaf_p"}
TARGETS = ROAD | PAINT | PAVING | CONCRETE | METAL | STREET_FRONT | LEAF
DETAIL = "kanto_road_hardware"
TILE = re.compile(r"KANTO_X([357])-([579])_Y([246])-([468])\.zlworld")


def image_bytes(image, format="PNG", **options):
    buffer = io.BytesIO()
    image.save(buffer, format=format, **options)
    return buffer.getvalue()


def dds(image, alpha):
    # Pillow encodes one BC level. Build the standard legacy DDS mip envelope.
    mode = "DXT5" if alpha else "DXT1"
    mip = image
    levels, header = [], bytearray()
    while True:
        encoded = io.BytesIO()
        mip.save(encoded, "DDS", pixel_format=mode)
        data = encoded.getvalue()
        if not levels:
            header = bytearray(data[:128])
        levels.append(data[128:])
        expected = ((mip.width+3)//4)*((mip.height+3)//4)*(16 if alpha else 8)
        if len(levels[-1]) != expected:
            raise ValueError("Invalid BC mip produced by Pillow")
        if mip.size == (1, 1):
            break
        mip = mip.resize((max(1,mip.width//2),max(1,mip.height//2)), Image.Resampling.BOX)
    flags = struct.unpack_from("<I", header, 8)[0]
    struct.pack_into("<I", header, 8, flags | 0x20000)
    struct.pack_into("<I", header, 20, len(levels[0]))
    struct.pack_into("<I", header, 28, len(levels))
    struct.pack_into("<I", header, 108, 0x401008)
    return bytes(header) + b"".join(levels)


def noise(width, height, cells_x, cells_y, rng):
    # A periodic border keeps the aggregate and runoff continuous across UV wraps.
    field = rng.random((cells_y,cells_x),dtype=np.float32)
    x = np.arange(width,dtype=np.float32)*cells_x/width
    y = np.arange(height,dtype=np.float32)*cells_y/height
    ix,iy = x.astype(int),y.astype(int)
    u,v = x-ix, y-iy
    u,v = u*u*(3-2*u),v*v*(3-2*v)
    nx,ny=(ix+1)%cells_x,(iy+1)%cells_y
    first=field[iy[:,None],ix]*(1-u)+field[iy[:,None],nx]*u
    next_row=field[ny[:,None],ix]*(1-u)+field[ny[:,None],nx]*u
    return (first*(1-v[:,None])+next_row*v[:,None]).astype(np.float32)-.5


def detail_atlas():
    # Two original inserts share a texture. The left is a slotted drainage
    # cover and the right is a narrow steel-and-rubber expansion joint.
    image=Image.new("RGBA",(256,128),(52,56,57,255))
    draw=ImageDraw.Draw(image)
    draw.rectangle((8,12,119,115),fill=(83,88,87),outline=(127,131,129),width=3)
    for row in range(24,107,12):
        draw.rounded_rectangle((18,row,108,row+5),radius=2,fill=(24,26,27))
        draw.line((19,row+5,107,row+5),fill=(108,111,107),width=1)
    for x in (14,113):
        for y in (19,109):
            draw.ellipse((x-2,y-2,x+2,y+2),fill=(36,38,39))
    draw.rectangle((140,10,245,118),fill=(75,80,78))
    draw.rectangle((167,10,218,118),fill=(31,32,31))
    draw.rectangle((164,10,168,118),fill=(117,119,113))
    draw.rectangle((218,10,222,118),fill=(113,114,107))
    for y in range(22,110,18):
        for x in (151,233):
            draw.ellipse((x-2,y-2,x+2,y+2),fill=(43,45,44))
    return image


def bake(name,image,original_normal):
    identity=name.split("@",1)[0]
    rng=np.random.default_rng(int.from_bytes(hashlib.sha256(identity.encode()).digest()[:8],"little"))
    rgb=np.asarray(image,dtype=np.float32)/255
    rgb=rgb.copy()
    height,width=rgb.shape[:2]
    luma=rgb[:,:,:3]@np.array([.2126,.7152,.0722],dtype=np.float32)
    coarse=noise(width,height,11,11,rng)
    aggregate=noise(width,height,min(width,241),min(height,241),rng)
    rel=aggregate*.04+coarse*.04
    roughness=np.full((height,width),.76,dtype=np.float32)
    bump=aggregate*.037
    if name in ROAD|PAINT:
        # Vary aggregate size and the fraction of dark bitumen. Paint uses
        # the same small pits at a lower contrast to keep its glyph legible.
        lane_axis=np.arange(width,dtype=np.float32)/width
        polished=np.exp(-((lane_axis-.26)/.11)**2)+np.exp(-((lane_axis-.75)/.10)**2)
        tire=polished[None,:] if name=="lane" else 0
        flecks=noise(width,height,min(width,383),min(height,383),rng)
        paint=np.clip((luma-.49)*5,0,1) if name in PAINT else 0
        rel=-(.065 if name=="asphalt" else .081)+aggregate*.093+flecks*.039+coarse*.071-.048*tire
        rel=rel*(1-.3*paint)-.045*paint
        roughness=.86-.12*tire+.13*aggregate-.17*paint+np.zeros_like(luma)
        bump=aggregate*.095+flecks*.042
    elif name in PAVING:
        rel=-.12-.16*np.clip((luma-.51)*3,0,1)+coarse*.16+aggregate*.055
        roughness=.67+coarse*.20+aggregate*.13
        bump=aggregate*.045
    elif name in CONCRETE:
        runoff=np.clip(noise(width,height,47,4,rng)*2.4-.18,0,1)
        pores=np.maximum(0,np.abs(aggregate)*3-.83)
        rel=-.035-.15*runoff+.10*coarse-.075*pores
        roughness=.81-.12*runoff+.16*aggregate
        bump=aggregate*.052+pores*.027
    elif name in METAL or name==DETAIL:
        streak=noise(width,height,61,11,rng)
        if name=="guard":
            # Soft shading from the original narrow profile, with weathered
            # zinc freckles. Coverage is inherited from the authored mask.
            band=np.cos((np.arange(height,dtype=np.float32)/height-.20)*2*np.pi)[:,None]
            rel=-.18+.09*band+.12*streak+.05*aggregate
        else:
            rel=-.035+.12*streak+.065*aggregate
        roughness=.56+.32*streak+.24*aggregate
        bump=aggregate*.022+streak*.012
    elif name in STREET_FRONT:
        # Large-area tinting keeps their existing authored storefront atlases
        # and separates subtly dirty cladding from polished panes.
        fine=noise(width,height,min(width,123),min(height,87),rng)
        rel=-.026+coarse*.048+fine*.030
        roughness=.68+coarse*.12+fine*.11
    elif name in LEAF:
        bright=np.clip((luma-.24)*2.1,0,1)
        neutral=.08+.10*bright
        rgb[:,:,:3]=rgb[:,:,:3]*(1-neutral[:,:,None])+luma[:,:,None]*neutral[:,:,None]
        rel=-.13-.11*bright+coarse*.06
        roughness=.83+aggregate*.1
    rgb[:,:,:3]*=(1+rel)[:,:,None]
    result=Image.fromarray(np.round(np.clip(rgb,0,1)*255).astype(np.uint8))
    dx=(np.roll(bump,1,axis=1)-np.roll(bump,-1,axis=1))*.75
    dy=(np.roll(bump,-1,axis=0)-np.roll(bump,1,axis=0))*.75
    if original_normal:
        old=np.asarray(original_normal.resize(image.size,Image.Resampling.BILINEAR),dtype=np.float32)/255
        dx+=old[:,:,3]*2-1
        dy+=old[:,:,1]*2-1
    divisor=np.maximum(1,np.hypot(dx,dy)/.94)
    dx,dy=dx/divisor,dy/divisor
    nz=np.sqrt(1-dx*dx-dy*dy)
    rg=np.clip(np.stack([roughness,(dy+1)*.5,np.ones_like(dy),(dx+1)*.5],axis=-1),0,1)
    normal=Image.fromarray(np.rint(rg*255).astype(np.uint8))
    normal_web=Image.fromarray(np.rint(np.stack([(dx+1)*.5,(dy+1)*.5,nz],axis=-1)*255).astype(np.uint8))
    roughness_web=Image.fromarray(np.rint(np.stack([np.ones_like(luma),np.clip(roughness,0,1),np.zeros_like(luma)],axis=-1)*255).astype(np.uint8))
    return result,normal,normal_web,roughness_web


def bake_catalog(source, destination, preview):
    web={}
    with ZipFile(source) as original, ZipFile(destination,"w",compression=ZIP_DEFLATED,compresslevel=3) as result:
        manifest=next(key for key in original.namelist() if key.endswith("/data/materials.json"))
        root=manifest[:-len("data/materials.json")]
        materials=json.loads(original.read(manifest))
        rows=materials+[{"material":DETAIL,"wrap":"repeat","alpha":"opaque","alphaRef":0,"doubleSided":False}]
        for item in original.infolist():
            if item.filename!=manifest:
                result.writestr(copy(item),original.read(item))
        for row in rows:
            name=row["material"]
            row["lookdev"]=True
            if name not in TARGETS and name!=DETAIL:
                continue
            color=detail_atlas() if name==DETAIL else Image.open(io.BytesIO(original.read(root+row["texture"]))).convert("RGBA")
            old=Image.open(io.BytesIO(original.read(root+row["normal"]))).convert("RGBA") if row.get("normal") else None
            diffuse,combined,normal_web,roughness_web=bake(name,color,old)
            alpha=row["alpha"]=="test"
            row["texture"]=f"lookdev/{name}.dds"
            row["normal"]=f"lookdev/{name}_n.dds"
            row["roughnessInNormal"]=True
            result.writestr(root+row["texture"],dds(diffuse,alpha))
            # A square 4K BC3 chain exceeds the MW per-texture limit. Keep the
            # 4K diffuse atlas and start the corresponding normal at its 2K mip.
            if combined.size==(4096,4096):
                combined=combined.resize((2048,2048),Image.Resampling.BOX)
            result.writestr(root+row["normal"],dds(combined,True))
            # MapNG embeds images as base64 and has a 128 MiB scene cap.
            # Its editor proxies preserve the design, while MW reads the
            # BC mip chains in the catalogue above.
            mip_diffuse,mip_normal,mip_roughness=diffuse.copy(),normal_web.copy(),roughness_web.copy()
            mip_diffuse.thumbnail((768,768),Image.Resampling.LANCZOS)
            mip_normal.thumbnail((384,384),Image.Resampling.LANCZOS)
            mip_roughness.thumbnail((160,160),Image.Resampling.BOX)
            if alpha:
                proxy=("image/png",image_bytes(mip_diffuse.quantize(colors=256,method=Image.Quantize.FASTOCTREE)))
            else:
                proxy=("image/jpeg",image_bytes(mip_diffuse.convert("RGB"),"JPEG",quality=88,optimize=True))
            web[name]=(proxy,
                       ("image/jpeg",image_bytes(mip_normal,"JPEG",quality=93,subsampling=0,optimize=True)),
                       ("image/png",image_bytes(mip_roughness,optimize=True)))
            if name in {"asphalt","lane","crosswalk","pave_plaza","soundwall","guard",DETAIL}:
                diffuse.thumbnail((400,400))
                diffuse.save(preview/f"{name}.png")
        result.writestr(manifest,json.dumps(rows,ensure_ascii=False,separators=(",",":")))
        road=json.loads(original.read(root+"data/roads.json"))
    return web,road


class Glb:
    def __init__(self,data):
        size=struct.unpack_from("<I",data,12)[0]
        self.doc=json.loads(data[20:20+size])
        start=28+size
        self.buffer=bytearray(data[start:start+self.doc["buffers"][0]["byteLength"]])
        self.replacements={}

    def append(self, data, target=None):
        off=(len(self.buffer)+3)&~3
        self.buffer.extend(bytes(off-len(self.buffer)))
        index=len(self.doc["bufferViews"])
        view={"buffer":0,"byteOffset":off,"byteLength":len(data)}
        if target:
            view["target"]=target
        self.doc["bufferViews"].append(view)
        self.buffer.extend(data)
        return index

    def array(self,index):
        acc=self.doc["accessors"][index]
        view=self.doc["bufferViews"][acc["bufferView"]]
        dtype=np.dtype({5121:"u1",5123:"<u2",5125:"<u4",5126:"<f4"}[acc["componentType"]])
        cols={"SCALAR":1,"VEC2":2,"VEC3":3,"VEC4":4}[acc["type"]]
        return np.ndarray((acc["count"],cols),dtype=dtype,buffer=self.buffer,
                          offset=view.get("byteOffset",0)+acc.get("byteOffset",0),
                          strides=(view.get("byteStride",cols*dtype.itemsize),dtype.itemsize))

    def add_array(self,values,kind,component,target):
        acc={"bufferView":self.append(values.tobytes(),target),"count":len(values),
             "type":kind,"componentType":component}
        if kind=="VEC3":
            acc["min"],acc["max"]=values.min(0).tolist(),values.max(0).tolist()
        self.doc["accessors"].append(acc)
        return len(self.doc["accessors"])-1

    def add_image(self,proxy,previous=None):
        mime,data=proxy
        if previous is None:
            view=self.append(data)
        else:
            view=self.doc["images"][self.doc["textures"][previous]["source"]]["bufferView"]
            # Leave other materials on their original image if this atlas is shared.
            if previous in self.shared_textures:
                view=self.append(data)
            else:
                self.replacements[view]=data
                self.doc["images"][self.doc["textures"][previous]["source"]]["mimeType"]=mime
                return previous
        index=len(self.doc["images"])
        self.doc["images"].append({"bufferView":view,"mimeType":mime})
        self.doc["textures"].append({"source":index})
        return len(self.doc["textures"])-1

    def materials(self,web):
        doc=self.doc
        uses=Counter(slot["index"] for m in doc["materials"] for slot in (
            m.get("pbrMetallicRoughness",{}).get("baseColorTexture",{}),
            m.get("pbrMetallicRoughness",{}).get("metallicRoughnessTexture",{}),
            m.get("normalTexture",{}),m.get("emissiveTexture",{})) if slot)
        images=Counter(texture["source"] for texture in doc["textures"])
        self.shared_textures={i for i,t in enumerate(doc["textures"]) if uses[i]>1 or images[t["source"]]>1}
        updated=0
        for material in doc["materials"]:
            name=material["name"]
            if name not in web:
                continue
            diffuse,normal,roughness=web[name]
            pbr=material.setdefault("pbrMetallicRoughness",{})
            for slots,slot,data in ((pbr,"baseColorTexture",diffuse),(pbr,"metallicRoughnessTexture",roughness),
                                    (material,"normalTexture",normal)):
                old=slots.get(slot,{}).copy()
                old["index"]=self.add_image(data,old.get("index"))
                slots[slot]=old
            pbr["metallicFactor"]=0.0
            pbr["roughnessFactor"]=1.0
            updated+=1
        return updated

    def encode(self):
        data=bytearray()
        for index,v in enumerate(self.doc["bufferViews"]):
            off=v.get("byteOffset",0)
            part=self.replacements.get(index)
            if part is None:
                part=self.buffer[off:off+v["byteLength"]]
            data.extend(bytes((-len(data))&3))
            v["byteOffset"],v["byteLength"]=len(data),len(part)
            data.extend(part)
        self.doc["buffers"][0]["byteLength"]=len(data)
        meta=json.dumps(self.doc,ensure_ascii=False,separators=(",",":")).encode()
        meta+=b" "*((-len(meta))&3)
        data.extend(bytes((-len(data))&3))
        return (struct.pack("<4sII",b"glTF",2,28+len(meta)+len(data))+
                struct.pack("<I4s",len(meta),b"JSON")+meta+
                struct.pack("<I4s",len(data),b"BIN\0")+data)


def station(points, metres):
    lengths=np.linalg.norm(np.diff(points[:,[0,2]],axis=0),axis=1)
    offsets=np.r_[0,np.cumsum(lengths)]
    i=np.searchsorted(offsets,metres,side="right")-1
    if i<0 or i>=len(lengths) or lengths[i]<.01:
        return None
    span=points[i+1]-points[i]
    centre=points[i]+span*((metres-offsets[i])/lengths[i])
    return centre,span[[0,2]]/lengths[i],abs(span[1])/lengths[i]


def ramp_requests(road):
    rows={row["id"]:row for row in road["ramps"]}
    trench=[row for row in rows.values() if row["kind"]=="trench"]
    jobs=[]
    for location in road["interchanges"]:
        for ramp in location["ramps"]:
            mouth=np.array(ramp["streetEnd"])
            row=rows.get(ramp["ramp"])
            tolerance=5 if row is not None else 3
            if row is None:
                row=min(trench,key=lambda r:min(np.linalg.norm(mouth-r["centreline"][i]) for i in (0,-1)))
            line=np.array(row["centreline"])
            if np.linalg.norm(mouth-line[-1])<np.linalg.norm(mouth-line[0]):
                line=line[::-1]
            if np.linalg.norm(mouth-line[0])>tolerance:
                raise ValueError(f"Ramp centreline does not start at {ramp['ramp']}")
            jobs.append((ramp["ramp"],line,ramp["type"]))
    return jobs


def local_contact_bake(glb,node,material,primitive,points):
    # Vertical panels generally share planar coordinates with their foot.
    # Use the authored profile of each column, independent of the area's grade.
    if not node.startswith(("barrier_","structure_","building_")):
        return 0
    if material not in CONCRETE and material not in STREET_FRONT:
        return 0
    if "COLOR_0" not in primitive["attributes"]:
        return 0
    rgba=glb.array(primitive["attributes"]["COLOR_0"])
    if rgba.dtype!=np.uint8:
        return 0
    key=np.round(points[:,[0,2]]*2).astype(np.int32)
    _,match=np.unique(key,axis=0,return_inverse=True)
    low=np.full(match.max()+1,np.inf)
    high=np.full(match.max()+1,-np.inf)
    np.minimum.at(low,match,points[:,1])
    np.maximum.at(high,match,points[:,1])
    by_point=points[:,1]-low[match]
    has_wall=high[match]-low[match]>.65
    mask=has_wall & (by_point<.55)
    if not mask.any():
        return 0
    strength=(.13 if node.startswith("building_") else .20)*np.exp(-by_point[mask]/.34)
    strength*=np.minimum(1,rgba[mask,:3].mean(1)/155)
    rgba[mask,:3]=np.rint(rgba[mask,:3]*(1-strength[:,None])).astype(np.uint8)
    return int(mask.sum())


class Pavement:
    def __init__(self,triangles):
        self.triangles=triangles
        self.low=triangles.min(1)
        self.high=triangles.max(1)
        lo=np.floor(self.low[:,[0,2]]/32).astype(np.int32)
        hi=np.floor(self.high[:,[0,2]]/32).astype(np.int32)
        spans=(hi-lo).max(0)
        keys,indices=[],[]
        for i in range(int(spans[0])+1):
            for j in range(int(spans[1])+1):
                cells=lo+[i,j]
                keep=np.flatnonzero((cells<=hi).all(1))
                if len(keep):
                    selected=cells[keep]
                    keys.append(selected[:,0]*65536+selected[:,1])
                    indices.append(keep)
        keys=np.concatenate(keys)
        indices=np.concatenate(indices)
        order=np.argsort(keys,kind="stable")
        distinct,starts=np.unique(keys[order],return_index=True)
        self.bins=dict(zip(distinct,np.split(indices[order],starts[1:])))

    def project(self,x,z,height):
        key=int(np.floor(x/32))*65536+int(np.floor(z/32))
        indices=self.bins.get(key)
        if indices is None:
            return None
        lo,hi=self.low[indices],self.high[indices]
        sel=((lo[:,0]<=x)&(hi[:,0]>=x)&(lo[:,2]<=z)&(hi[:,2]>=z)&
             (lo[:,1]<=height+.30)&(hi[:,1]>=height-.30))
        a,b,c=np.moveaxis(self.triangles[indices[sel]],1,0)
        u,v=b-a,c-a
        det=u[:,0]*v[:,2]-u[:,2]*v[:,0]
        mask=np.abs(det)>1e-7
        a,b,c,u,v,det=[arr[mask] for arr in (a,b,c,u,v,det)]
        rx,rz=x-a[:,0],z-a[:,2]
        s=(rx*v[:,2]-rz*v[:,0])/det
        t=(u[:,0]*rz-u[:,2]*rx)/det
        hits=(s>=-1e-5)&(t>=-1e-5)&(s+t<=1+1e-5)
        y=a[:,1]+s*u[:,1]+t*v[:,1]
        y=y[hits&(np.abs(y-height)<.30)]
        return None if not len(y) else float(y.max())


def inspect_mesh(glb,instance):
    doc=glb.doc
    transforms=("matrix","rotation","translation","scale","children")
    active=doc["scenes"][doc.get("scene",0)]["nodes"]
    if any(set(doc["nodes"][idx])&set(transforms) for idx in active) or any(
            instance.get(key,0) for key in ("pitch","rotation","roll")) or instance["scale"]!=1:
        raise ValueError("Ramp lookdev requires the authored MapNG translation-only layout")
    low,high=np.full(3,np.inf),np.full(3,-np.inf)
    surfaces,wall_caps=[],[]
    baked=0
    for idx in active:
        node=doc["nodes"][idx]
        if "mesh" not in node:
            continue
        label=node.get("name","")
        for prim in doc["meshes"][node["mesh"]]["primitives"]:
            attr=prim["attributes"]["POSITION"]
            points=glb.array(attr)
            np.minimum(low,points.min(0),out=low)
            np.maximum(high,points.max(0),out=high)
            material=doc["materials"][prim["material"]]["name"]
            baked+=local_contact_bake(glb,label,material,prim,points)
            if label.startswith("structure_") and material=="stone_wall":
                wall_caps.append((attr,points))
            if label.startswith("terrain_") and material in ROAD:
                faces=glb.array(prim["indices"]).reshape(-1,3)
                faces=points[faces]
                u,v=faces[:,1]-faces[:,0],faces[:,2]-faces[:,0]
                horizontal=np.abs(np.cross(u,v)[:,1])>1e-7
                if horizontal.any():
                    surfaces.append(faces[horizontal])
    pivot=(low+high)/2
    pivot[1]=low[1]
    shift=np.asarray(instance["p"])-pivot
    pavement=Pavement(np.concatenate(surfaces)+shift) if surfaces else None
    lowered=0
    if pavement:
        for attr,points in wall_caps:
            world=points+shift
            keys=np.rint(world[:,[0,2]]*200).astype(np.int32)
            _,inverse=np.unique(keys,axis=0,return_inverse=True)
            bottom=np.full(inverse.max()+1,np.inf)
            np.minimum.at(bottom,inverse,world[:,1])
            # Shallow intrusion of a wall cap into an authored driving
            # surface. Sidewalk faces and legitimate wall bases stay intact.
            for i in np.flatnonzero(world[:,1]-bottom[inverse]>.12):
                x,y,z=world[i]
                hit=pavement.project(x,z,y)
                if hit is None or not .025<y-hit<.19:
                    continue
                adjacent=[pavement.project(x+u,z+v,y) for u,v in ((.10,0),(-.10,0),(0,.10),(0,-.10))]
                if any(v is None or abs(v-hit)>.07 for v in adjacent):
                    continue
                target=min([hit,*adjacent])-.023-shift[1]
                if target>=low[1]:
                    points[i,1]=target
                    lowered+=1
            accessor=doc["accessors"][attr]
            accessor["min"],accessor["max"]=points.min(0).tolist(),points.max(0).tolist()
    return pavement,shift,low,high,baked,lowered


def ramp_mesh(glb,pavement,shift,low,high,jobs):
    positions,uv,faces=[],[],[]
    items=[]
    tile_low,tile_high=low+shift,high+shift
    for name,line,kind in jobs:
        for detail,distance,half_width,half_length in (("drain",17.0,.18,.30),("joint",58.5,1.85,.04)):
            sample=station(line,distance)
            if sample is None:
                continue
            centre,direction,grade=sample
            if detail=="joint" and grade<.014:
                continue
            if np.any(centre[[0,2]]<tile_low[[0,2]]+1) or np.any(centre[[0,2]]>tile_high[[0,2]]-1):
                continue
            side=np.array([direction[1],-direction[0]])
            for offset in ((-2.75,2.75,-2.2,2.2) if detail=="drain" else (0.,)):
                corners=[centre[[0,2]]+side*(offset+u*half_width)+direction*v*half_length
                         for u,v in ((-1,-1),(1,-1),(1,1),(-1,1))]
                probes=[pavement.project(x,z,centre[1]) for x,z in corners]
                if any(y is None for y in probes):
                    continue
                raw=np.array([[x,y+.011,z] for (x,z),y in zip(corners,probes)])-shift
                if not (np.all(raw>=low) and np.all(raw<=high)):
                    continue
                if abs(probes[0]+probes[2]-probes[1]-probes[3])>.05:
                    continue
                start=len(positions)
                positions.extend(raw)
                u0,u1=(9/256,119/256) if detail=="drain" else (142/256,244/256)
                uv.extend(((u0,.10),(u1,.10),(u1,.90),(u0,.90)))
                faces.extend((start,start+2,start+1,start,start+3,start+2))
                items.append(dict(ramp=name,detail=detail,position=np.mean(raw+shift,axis=0).tolist(),
                                  grade=round(float(grade),4),direction=direction.tolist(),
                                  rampType=kind,widthMeters=2*half_width))
                break
    if not items:
        return []
    doc=glb.doc
    material=len(doc["materials"])
    doc["materials"].append({"name":DETAIL,"pbrMetallicRoughness":{}})
    pos=glb.add_array(np.asarray(positions,dtype="<f4"),"VEC3",5126,34962)
    tex=glb.add_array(np.asarray(uv,dtype="<f4"),"VEC2",5126,34962)
    inds=glb.add_array(np.asarray(faces,dtype="<u4"),"SCALAR",5125,34963)
    primitive={"attributes":{"POSITION":pos,"TEXCOORD_0":tex},"indices":inds,"material":material}
    mesh=len(doc["meshes"])
    doc["meshes"].append({"primitives":[primitive]})
    node=len(doc["nodes"])
    doc["nodes"].append({"name":"detail_KANTO_ramp_hardware","mesh":mesh})
    doc["scenes"][doc.get("scene",0)]["nodes"].append(node)
    return items


def derive_tile(source,destination,web,jobs):
    report={"tile":source.name,"bakedVertices":0,"loweredWallVertices":0,"materials":0,"rampMeshes":[]}
    with ZipFile(source) as archive, ZipFile(destination,"w",compression=ZIP_DEFLATED,compresslevel=3) as result:
        project=json.loads(archive.read("scene.json"))
        for instance in project["objects"]:
            key=instance["type"]
            model=project["models"][key]
            glb=Glb(base64.b64decode(model["data"],validate=True))
            pavement,shift,low,high,baked,lowered=inspect_mesh(glb,instance)
            report["bakedVertices"]+=baked
            report["loweredWallVertices"]+=lowered
            if key.endswith("01_roads") and pavement:
                report["rampMeshes"].extend(ramp_mesh(glb,pavement,shift,low,high,jobs))
            report["materials"]+=glb.materials(web)
            model["data"]=base64.b64encode(glb.encode()).decode("ascii")
        encoded=json.dumps(project,ensure_ascii=False,separators=(",",":")).encode()
        if len(encoded)>128<<20:
            raise ValueError(f"{source.name} exceeds the editor's 128 MiB scene limit")
        result.writestr("scene.json",encoded)
        for info in archive.infolist():
            if info.filename!="scene.json":
                result.writestr(copy(info),archive.read(info))
    report["sceneBytes"]=len(encoded)
    return report


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source",type=Path)
    parser.add_argument("output",type=Path)
    args=parser.parse_args()
    assets=args.output/"Tiles"
    previews=args.output/"material-previews"
    for folder in (assets,previews):
        folder.mkdir(parents=True,exist_ok=True)
    tiles=sorted(f for f in args.source.glob("KANTO_*.zlworld") if TILE.fullmatch(f.name))
    if len(tiles)!=9:
        raise ValueError("Expected the nine revised, non-prototype KANTO source tiles")
    web,roads=bake_catalog(args.source/"KANTO_9tiles_codex.zip",args.output/"KANTO-Lookdev-Materials.zip",previews)
    jobs=ramp_requests(roads)
    per_tile=[]
    for path in tiles:
        report=derive_tile(path,assets/path.name,web,jobs)
        per_tile.append(report)
        print(path.stem,report["bakedVertices"],len(report["rampMeshes"]),report["sceneBytes"],flush=True)
    meshes=[m for t in per_tile for m in t["rampMeshes"]]
    print("Total",len(meshes),dict(Counter(m["detail"] for m in meshes)),flush=True)
    manifest={"rampsInSource":len(jobs),"rampsWithProjectedDetail":len({m["ramp"] for m in meshes}),
              "bakedMaterialNames":sorted(web),"tiles":per_tile}
    (args.output/"lookdev-report.json").write_text(json.dumps(manifest,ensure_ascii=False,indent=2),encoding="utf8")


if __name__=="__main__":
    main()
