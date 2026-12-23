"""UG2 scenery and animation placements in a W2C generation's native prop catalog."""
from collections import Counter, defaultdict
import struct

import numpy as np
from mw_attribute_hash import attribute_hash


def unlit_warning_lens(raw):
    """Preserve the orange lens pattern and alpha in its unlit animation frame."""
    from io import BytesIO
    from PIL import Image, ImageEnhance
    from compile_assembly import to_dds

    width, height, _, alpha, levels = struct.unpack_from("<5I", raw)
    with Image.open(BytesIO(to_dds(raw)[0])) as bitmap:
        frame = ImageEnhance.Brightness(bitmap.convert("RGBA")).enhance(.15)
    output = bytearray(struct.pack("<5I", width, height, 0x41424752, alpha, levels))
    for level in range(levels):
        size = max(1, width >> level), max(1, height >> level)
        output.extend(frame.resize(size, Image.Resampling.BOX).tobytes())
    return bytes(output)


def chunks(data, first, end):
    while first + 8 <= end:
        kind, size = struct.unpack_from("<II", data, first)
        start = first + 8
        if start + size > end:
            raise ValueError("Native prop model chunk length")
        if kind == 0x134011:
            yield (start + 15) & ~15
        if kind & 0x80000000:
            yield from chunks(data, start, start + size)
        first = start + size


def templates(base):
    params = base.read(61,"native/prop-parameters")
    names = {struct.unpack_from("<I",params,i)[0]:params[i+4:i+68].split(b"\0")[0].decode()
             for i in range(8,len(params),68)}
    convex=base.read(61,"native/prop-convex")
    boxes={}
    p=8
    while p<len(convex):
        kind,length=struct.unpack_from("<II",convex,p)
        if p+8+length>len(convex):raise ValueError("MW bounds pack extent")
        if kind==0x3b901:
            start=(p+8+15)&~15
            key,=struct.unpack_from("<I",convex,start)
            half=np.array(struct.unpack_from("<3h",convex,start+32))*.001
            pivot=np.array(struct.unpack_from("<3h",convex,start+40))*.001
            boxes[key]=(half,pivot)
        p+=8+length
    trees = base.read(61,"native/prop-hierarchies")
    roots = {}
    at = 8
    while at < len(trees):
        asset, size, model = struct.unpack_from("<III",trees,at)
        roots[asset] = model
        at += size + 8
    solids = base.read(61,"native/prop-models")
    geometry = {}
    for p in chunks(solids,0,len(solids)):
        lo, hi = [np.array(struct.unpack_from("<3f",solids,p+k)) for k in (32,48)]
        geometry[struct.unpack_from("<I",solids,p+16)[0]]=(lo,hi)
    bank = base.read(61,"native/prop-placements")
    grouped = defaultdict(list)
    seen = set()
    for i in range((len(bank)-8)//64):
        asset, = struct.unpack_from("<I",bank,8+i*64+32)
        if asset not in seen and roots[asset] in geometry:
            name=names[asset]
            grouped[name.removeprefix("w2v2_").removeprefix("p1_")].append(
                (i,*geometry[roots[asset]],name,*boxes[asset]))
            seen.add(asset)
    return grouped


def family(name):
    """Only called for placements that UG2 explicitly registers as movable."""
    if name.startswith("XS_"):
        return "bumper" if "BUMPER" in name else "ironpole" if "MEDIANPOLE" in name else "signpost"
    for token, kind in (("BARREL","crsh_barrel"),("GARBAGECAN","garbg_can"),("TABLE","table"),
                        ("BENCH","bench"),("ROADBARRIER","sawhorse"),("CHAIR","chair"),
                        ("DOOR","metal_gate"),("FENCE","chlink_fnc")):
        if token in name:
            return kind
    raise ValueError(f"Missing native prop family for {name}")


# Row vectors. Source solids use Z up, the editor uses Y up, MW physics uses
# mirrored coordinates relative to the W2C renderer.
TO_EDITOR = np.array([[1,0,0],[0,0,-1],[0,1,0]])
TO_PHYSICS = np.array([[0,0,1],[-1,0,0],[0,1,0]])


def quaternion(rows):
    """Unit XYZW quaternion for a row-vector rotation."""
    a,b,c = rows
    k = [[a[0]-b[1]-c[2], a[1]+b[0], a[2]+c[0], b[2]-c[1]],
         [a[1]+b[0], b[1]-a[0]-c[2], b[2]+c[1], c[0]-a[2]],
         [a[2]+c[0], b[2]+c[1], c[2]-a[1]-b[1], a[1]-b[0]],
         [b[2]-c[1], c[0]-a[2], a[1]-b[0], rows.trace()]]
    return np.linalg.eigh(k)[1][:,-1]


def rotation(q):
    x,y,z,w = q / np.linalg.norm(q)
    return np.array([[1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w)],
                     [2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w)],
                     [2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y)]])


def geometry(parts, aliases):
    output=bytearray(struct.pack("<I",len(parts)))
    corners=[]
    for _,tex,v,faces in parts:
        xyz=(v[:,:3] @ TO_EDITOR.T).astype("<f4")
        corners.append(xyz)
        gpu=np.ones((len(v),10),"<f4")
        gpu[:,:3]=xyz
        gpu[:,7:9]=v[:,3:5]
        normals=np.zeros_like(xyz)
        tri=xyz[faces]
        n=np.cross(tri[:,1]-tri[:,0],tri[:,2]-tri[:,0])
        for ix in faces.T:
            np.add.at(normals,ix,n)
        gpu[:,3:6]=normals/np.maximum(np.linalg.norm(normals,axis=1,keepdims=True),1e-10)
        r,g,b,a=(v[:,5:9].clip(0,1)*255).round().astype("<u4").T
        gpu.view("<u4")[:,6]=a<<24|r<<16|g<<8|b
        output.extend(struct.pack("<3I",aliases.get(tex,aliases[0]),len(v),faces.size))
        output.extend(gpu.tobytes())
        output.extend(faces.astype("<u4").tobytes())
    points=np.vstack(corners)
    return bytes(output),(points.min(axis=0),points.max(axis=0))


def native_pose(data, bounds, bank, placement):
    pose=np.array(data["matrix"]).reshape(4,4) @ placement
    lo,hi=bounds
    size=np.maximum(np.linalg.norm(pose[:3,:3],axis=1)*(hi-lo),.05)
    template,tl,th,parent,half,pivot=min(bank[family(data["name"].upper())],key=lambda row:
        np.linalg.norm(np.log(np.maximum(row[2]-row[1],.05)/size)))
    source_anchor=(lo+hi)/2
    source_anchor[2]=lo[2]
    target_anchor=(tl+th)/2
    target_anchor[2]=tl[2]
    physics=data.get("physics")
    if physics:
        source_anchor=np.asarray(physics["center"])
        target_anchor=pivot @ TO_PHYSICS.T
    u,_,vh=np.linalg.svd(pose[:3,:3]); ortho=u@vh
    if np.linalg.det(ortho)<0:
        u[:,-1]*=-1;ortho=u@vh
    position=pose[3,:3]+source_anchor@pose[:3,:3]-target_anchor@ortho
    q=quaternion(TO_PHYSICS.T@ortho@TO_PHYSICS)
    profile=None
    if physics:
        mass=float(physics["mass"])*1000
        # UG2 inertia uses tonne m² in solid XYZ. MW scales twice the box
        # inertia of the collision root in body axes (Y, Z, X of the solid).
        inertia=np.asarray(physics["inertia"])*1000
        second=(inertia.sum()/2-inertia)*np.sum(pose[:3,:3]**2,axis=1)
        desired=(second.sum()-second)[[1,2,0]]
        dimensions2=(2*half)**2
        moment=desired/(mass/6*(dimensions2.sum()-dimensions2))
        if not np.isfinite(moment).all() or min(moment)<=0 or mass<=0:
            raise ValueError(f"Invalid inertia for {physics['name']}")
        profile=dict(parent=parent,mass=mass,moment=moment.tolist())
    return struct.pack("<I7f",template,*q,*(position@TO_PHYSICS)),pose,profile


def sample(track,time):
    values=np.reshape(track["values"],(-1,track["width"]))
    frame=min(time*track["fps"],len(values)-1)
    i=int(frame); a,b=values[i],values[min(i+1,len(values)-1)]
    t=frame-i
    if track["width"]==4:
        a=a/np.linalg.norm(a);b=b/np.linalg.norm(b)
        dot=np.dot(a,b)
        if dot<0:b=-b;dot=-dot
        if dot<.9995:
            angle=np.arccos(dot)
            return (np.sin((1-t)*angle)*a+np.sin(t*angle)*b)/np.sin(angle)
    return a+(b-a)*t


def animated_pose(part,t):
    m=np.array(part["matrix"]).reshape(4,4)
    if any(part[k] for k in ("rotation","scale","translation")):
        scale=np.linalg.norm(m[:3,:3],axis=1)
        if np.linalg.det(m[:3,:3])<0:scale[0]*=-1
        rot=m[:3,:3]/np.where(abs(scale)>1e-8,scale,1)[:,None]
        if part["rotation"]:rot=rotation(sample(part["rotation"],t))
        if part["scale"]:scale=sample(part["scale"],t)
        m[:3,:3]=scale[:,None]*rot
        if part["translation"]:m[3,:3]=sample(part["translation"],t)
    return m


def panorama_asset(env, models, placement, transform):
    """Keep UG2's render-section membership and transform its visibility polygons with the city."""
    instances = env["panorama"]
    sections = defaultdict(list)
    rows = []
    for index, item in enumerate(instances):
        model = item["model"]
        if model not in models:
            raise ValueError(f"Missing Bayview panorama mesh {model:08x}")
        matrix = np.array(item["matrix"]).reshape(4, 4) @ placement
        rows.append(struct.pack("<I", model) + matrix.astype("<f4").tobytes())
        sections[item["section"]].append(index)
    zones = []
    for zone in env["zones"]:
        visible = sorted({i for section in zone["sections"] for i in sections[section]})
        if not visible:
            continue
        # Source visibility uses the horizontal plane. The renderer uses XY, Z up.
        ring = transform(np.array([[x, 0, z] for x, z in zone["outline"]]))[:, :2]
        zones.append(struct.pack("<3I", zone["id"], len(ring), len(visible)) +
                     ring.astype("<f4").tobytes() + np.asarray(visible, "<u4").tobytes())
    if rows and not zones:
        raise ValueError("Bayview panorama has no source visibility zones")
    return struct.pack("<3I", 1, len(rows), len(zones)) + b"".join(rows + zones), len(zones)


def compile_environment(archive, env, transform, aliases, base, build_id):
    from bundle import Reader
    from compile_assembly import read_batches
    stock = base.name.lower() == "l2ra.bun"
    native_assets = {}
    if stock:
        from stock_rockport import stock_catalog
        bank, native_assets = stock_catalog(base)
        original_vault = (base.parent.parent/"GLOBAL"/"attributes.bin").read_bytes()
    else:
        reader=Reader(base.parent/"generations"/build_id/"World")
        try:
            bank=templates(reader)
            original_vault=reader.read(62,"native-vault/attributes.bin")
        finally:
            reader.close()
    placement=np.eye(4)
    # Subtract the editor pivot once, with double precision on the rotation.
    origin=transform(np.zeros(3))
    placement[:3,:3]=(transform(1024*TO_EDITOR)-origin)/1024
    placement[3,:3]=origin
    models={};bounds={}
    for name in sorted(n for n in archive.namelist() if n.startswith("models/")):
        model=int(name[7:-4],16)
        models[model],bounds[model]=geometry(read_batches(archive.read(name),True),aliases)
    # Only referenced entries are loaded. A separate namespace keeps source
    # solid hashes independent of MW and Tri-City.
    poses=[];skins=[];counts=Counter();profiles={};profile_keys=[]
    for prop in env["props"]:
        id=prop["model"]
        record,mat,profile=native_pose(prop,bounds[id],bank,placement)
        if profile:
            # Quantized source placements can give identical models slightly
            # different scales. Share profiles only when the stored data agree.
            import hashlib
            tag=hashlib.sha256(struct.pack("<4f",profile["mass"],*profile["moment"])).hexdigest()[:12]
            name=f"zl_u2_{prop['physics']['key']:08x}_{struct.unpack_from('<I',record)[0]}_{tag}"
            profiles[name]=profile
            profile_keys.append(struct.pack("<I",attribute_hash(name)))
        skins.append(struct.pack("<II",len(poses),id)+mat.astype("<f4").tobytes())
        poses.append(record);counts[family(prop["name"].upper())]+=1
    motions=[]
    for instance in env["Instances"]:
        tree=env["Trees"][instance["tree"]]
        end=max((len(track["values"])/track["width"]-1)/track["fps"] for part in tree
                for track in (part["translation"],part["rotation"],part["scale"]) if track)
        count=max(1,round(15*(end+instance["delay"])/instance["speed"]))
        if count>100000:raise ValueError("Bayview motion frame count")
        world=np.array(instance["matrix"]).reshape(4,4) @ placement
        frames=defaultdict(bytearray)
        for f in range(count):
            t=min(f*instance["speed"]/15,end)
            chain=[]
            for i,part in enumerate(tree):
                m=animated_pose(part,t)
                parent=part["parent"]
                chain.append(m@chain[parent] if parent>=0 else m)
                if part["model"] in models:
                    frames[i].extend((chain[-1]@world).astype("<f4").tobytes())
        for i,raw in frames.items():
            motions.append(struct.pack("<II",tree[i]["model"],count)+raw)
    def table(magic,rows):
        return struct.pack("<II",magic,len(rows))+b"".join(rows)
    assets={(61,"native/bayview-prop-placements"):table(0x50554354,poses),
            (61,"native/bayview-prop-visuals"):table(0x31534355,skins),
            (51,"environment/bayview-models"):table(1,[struct.pack("<I",k)+v for k,v in models.items()]),
            (51,"environment/bayview-motions"):table(1,motions)}
    summary=dict(movableProps=len(poses),physicsFamilies=dict(counts),motionParts=len(motions),models=len(models))
    lights=[]
    for light in env.get("lights",[]):
        xyz=np.asarray(light["position"]) @ placement[:3,:3]+origin
        direction=np.asarray(light["direction"]) @ placement[:3,:3]
        length=np.linalg.norm(direction)
        color=light["color"]
        rgb=[((color>>shift)&255)/255 for shift in (0,8,16)]
        radius=light["range"]*np.linalg.norm(placement[0,:3])
        intensity=light["intensity"]
        # A modest chroma lift for coloured fixtures; neutral lamps retain
        # their source intensity. Preserve the brightest channel.
        peak=max(rgb)
        rgb=[max(0.,peak+(c-peak)*1.12) for c in rgb]
        if not np.isfinite([*xyz,*direction,radius,intensity]).all():
            raise ValueError("Invalid UG2 light")
        if intensity<=0 or radius<=0 or not any(rgb):
            continue
        # UG2 supplies a direction and attenuation distances but no cone angles.
        # Keep the authored radius and colour with MW's broad local light.
        direction=direction/length if length else np.array([0,0,-1])
        lights.append(struct.pack("<11fI2fI",*xyz,*rgb,intensity,radius,*direction,1,1.,-1.,0))
    if lights:
        assets[51,"environment/bayview-lights"]=table(0x324c4d57,lights)
    summary.update(sourceLights=len(env.get("lights",[])),localLights=len(lights))
    if profiles:
        from prop_attributes import append_profiles
        if len(profile_keys)!=len(poses):raise ValueError("Mixed source physics coverage")
        # UC XOs_ConstructionSignA_1 resolves to construction_sign_detach
        # (068AC57B), including these inherited light_metal_detach fields.
        board="zl_uc_068ac57b"
        if not stock: profiles[board]=dict(parent="w2v2_signpost",mass=100,moment=[1.5]*3,detach=20,noCarEffect=False,simplify=False)
        assets[62,"native-vault/prop-attributes.bin"]=append_profiles(original_vault,profiles)
        assets[61,"native/bayview-prop-attributes"]=table(1,profile_keys)
        summary.update(sourcePhysicsPlacements=len(profile_keys),nativePhysicsProfiles=len(profiles))
    if env.get("panorama"):
        data, zones = panorama_asset(env, models, placement, transform)
        assets[51,"environment/bayview-panorama"] = data
        summary.update(panoramaInstances=len(env["panorama"]), panoramaZones=zones)
    assets.update(native_assets)
    return assets,summary
