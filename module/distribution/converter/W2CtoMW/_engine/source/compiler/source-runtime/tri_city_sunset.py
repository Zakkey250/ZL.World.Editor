"""Convert UC Sunset zone attributes and original sky textures for the MW renderer."""
import argparse
import json
import re
import struct
from pathlib import Path
import numpy as np
from scipy.spatial import cKDTree
from terrain_compile import Container, GPU, scene

def convert(root, ir, gpu_root, visual, placement, day_sky, output):
    profiles = json.loads(visual.read_bytes())
    parents = json.loads(Path(str(visual) + ".parents").read_bytes())
    profiles = {key.split("/")[1]: value for key, value in profiles.items() if key.startswith("zone_visual_style/")}
    names = ["default"] + sorted(key for key in profiles if key.startswith("l8_"))
    def effective(key):
        return (effective(parents[key]) if parents[key] else {}) | profiles[key]
    def rgb(record, key):
        return [record[key][component] for component in "XYZ"]
    def zone(code):
        area, number = re.fullmatch(r"(A|B|C|D|IN|CW)([1-9])", code).groups()
        if area in {"A","B"}:
            return "l8_" + area.lower()
        if area == "CW":
            return "l8_c_scenery_causeway" + (number if number != "1" else "")
        return "l8_" + ("interstate" if area == "IN" else area.lower()) + (number if number != "1" else "") + "_scenery"
    records = bytearray()
    for name in names:
        row = effective(name)
        scalar = lambda field: row[field]["Value"]
        style = scalar("SkyDomeStyle")
        if style not in (2,6): raise ValueError("Unknown exterior dome")
        records.extend(struct.pack("<I22f",style,scalar("SkyDomeRotation"),scalar("SunIntensity"),
            *rgb(row,"SunColour"),*rgb(row,"AmbientColour"),*rgb(row,"SHColour"),*rgb(row,"FogColour"),
            scalar("FogNear"),scalar("FogFar"),scalar("FogExponent"),*rgb(row,"FogColourFar"),
            scalar("SunLongitude"),scalar("SunLatitude")))
    # A named UC road model identifies its authored district. Derive a bounded lookup
    # from actual placed road geometry; the MW zone indices belong to a different map.
    scenes, models = Container(ir,"scenes"), GPU(gpu_root)
    samples, ids = [], []
    offset = np.asarray(json.loads(placement.read_bytes())["translation"])
    for key in scenes.entries:
        entry = scene(scenes.get(key),info_index_offset=30)
        for i in range(entry["instanceCount"]):
            instance=entry["instances"][i*96:(i+1)*96]
            info_id,=struct.unpack_from("<h",instance,30)
            info=entry["infos"][info_id*72:(info_id+1)*72]
            label=bytes(info[:24]).split(b"\0")[0].decode().upper()
            match=re.match(r"RD_((?:IN|CW|[ABCD])[1-9])_",label)
            if not match: continue
            district=zone(match[1])
            if district not in names:continue
            model=next((models.rows.get(f"{h:08x}") for h in struct.unpack_from("<4I",info,24)
                        if f"{h:08x}" in models.rows),None)
            if not model: continue
            bounds=np.array(model["metadata"]["bounds"])
            center=(bounds[:3]+bounds[3:])/2
            matrix=np.array([struct.unpack_from("<3f",instance,j) for j in (48,64,80)])
            point=center@matrix+struct.unpack_from("<3f",instance,32)+offset
            samples.append(point[:2]); ids.append(names.index(district))
    samples=np.asarray(samples)
    cell=100
    low=np.floor(samples.min(0)/cell)*cell
    nx,ny=np.ceil((samples.max(0)-low)/cell).astype(int)+1
    grid=np.stack(np.meshgrid(np.arange(nx),np.arange(ny)),axis=-1)*cell+low
    _, neighbor=cKDTree(samples).query(grid)
    data=struct.pack("<8sIII3f",b"UCSUNS01",len(names),nx,ny,*low,cell)+records+np.asarray(ids,"u1")[neighbor].tobytes()
    output.mkdir(parents=True,exist_ok=True)
    (output/"sunset.bin").write_bytes(data)
    textures=Container(root,"textures")
    keys={row["metadata"]["texture"]["Name"]:key for key,row in textures.entries.items()}
    bank=bytearray(day_sky.read_bytes())
    pos=0
    for i in range(1,5):
        nv,ni,w,h=struct.unpack_from("<4I",bank,pos);pos+=16+nv*20+ni*2
        dd=bytes(textures.get(keys[f"SKY_STYLE_06_LAYER{i}"]))
        if struct.unpack_from("<2I",dd,12)!=(h,w) or dd[84:88]!=b"DXT5":raise ValueError("Style 06 geometry/texture mismatch")
        bank[pos:pos+w*h]=dd[128:128+w*h];pos+=w*h
    if pos!=len(bank):raise ValueError("Invalid sky bank extent")
    (output/"sky06.bin").write_bytes(bank)
    print(f"{len(names)} outdoor profiles, {len(samples)} mapped road instances, {nx}x{ny} grid")
    (visual.parent/"sunset-zone-conversion.json").write_text(json.dumps(dict(profiles=names,sourceRoadInstances=len(samples),
        grid=[int(nx),int(ny)],spacingMeters=cell,landmarkZone=names[ids[cKDTree(samples).query(json.loads(placement.read_bytes())["landing"][:2])[1]]],
        mapping="nearest original named UC road placement with interpolation",forwardColorSpace="MW SunSet HDR"),indent=2))
if __name__=="__main__":
    parser=argparse.ArgumentParser()
    for k in ("sky_ir","world_ir","gpu","visual","placement","day_sky","output"):parser.add_argument(k,type=Path)
    a=parser.parse_args();convert(*vars(a).values())
