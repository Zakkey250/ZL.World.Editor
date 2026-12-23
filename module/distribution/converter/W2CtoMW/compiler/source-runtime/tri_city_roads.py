"""Append the registered Tri-City Bay road graph and bridge to an MW master."""

from collections import defaultdict
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
from tempfile import TemporaryDirectory

import numpy as np

from calculate_port import chunk, read_graph
from native_traffic import source_tables
from traffic_geometry import ORDER, align8, cost_rows, inside, polygons, registry, replace_children, replace_top
from tri_city_bay import digest, place_points, yaw_matrix
from tri_city_connection import physics_axes, render_axes


ROAD_RESOURCES = {"RNnd": 32, "RNsg": 22, "RNpf": 64, "RNrd": 8}
ORIGINAL_MASTER = "0f17f39a763013aacb204f73ff261108933106710bf4c46dc650a8833f953d17"


def placements_match(placement):
    values = [*placement["translation"], placement.get("yawDegrees", 0)]
    if len(values) != 4 or not np.isfinite(values).all():
        raise ValueError("Tri-City Bay road placement must contain a finite translation and yaw")
    return values


def converted_polygons(source, placement):
    added = []
    pos = 0
    while pos < len(source):
        aa, bb, key, n = struct.unpack_from("<IIHB",source,pos)
        end = pos + 48 + n * 8
        if (aa,bb)!=(11,11) or n < 3 or end > len(source):
            raise ValueError("UC path polygon bounds")
        row = bytearray(source[pos:pos+12] + source[pos+24:end])
        coords = np.frombuffer(row,dtype="<f4",offset=36).reshape(-1,2)
        new_points = place_points(np.c_[coords,np.zeros(len(coords))],placement)[:,:2]
        coords[:] = new_points
        center = place_points(np.array((*struct.unpack_from("<2f",row,28),0.)),placement)
        struct.pack_into("<6f",row,12,*new_points.min(0),*new_points.max(0),*center[:2])
        added.append(bytes(row))
        pos=end
    return b"".join(added)


def convert_road_resources(undercover, placement):
    source = source_tables(chunk(undercover, 0x3b800))
    positions, _, stats = read_graph(undercover)
    positions = physics_axes(place_points(render_axes(positions), placement))
    nodes = bytearray(source["RNnd"]["data"])
    edges = bytearray(source["RNsg"]["data"])
    rotation = yaw_matrix(placement.get("yawDegrees", 0))
    for i, position in enumerate(positions):
        struct.pack_into("<3f", nodes, i * 32, *position)
    for i in range(stats["segments"]):
        at = 22 * i + 16
        vectors = np.asarray(struct.unpack_from("<6b", edges, at)).reshape(2, 3)
        rotated = physics_axes(render_axes(vectors) @ rotation.T)
        struct.pack_into("<6b", edges, at, *np.round(rotated).clip(-127, 127).astype(int).ravel())
    raw_polygons = chunk(chunk(undercover, 0x80034150), 0x34152)
    resources = {tag: source[tag]["data"] for tag in ("RNpf", "RNrd")}
    resources.update(RNnd=bytes(nodes), RNsg=bytes(edges), positions=positions.astype("<f8").tobytes(),
                     paths=converted_polygons(raw_polygons, placement))
    return resources, stats["component_sizes"]


def write_road_pack(original, placement, output):
    if len(original) != 2866560 or sha256(original).hexdigest() != ORIGINAL_MASTER:
        raise ValueError("Unsupported Undercover road original")
    if output.exists() or not output.parent.is_dir():
        raise ValueError("Choose a new road pack directory")
    resources, components = convert_road_resources(original, placement)
    with TemporaryDirectory(dir=output.parent, prefix=".city-roads-") as folder:
        pack = Path(folder)
        files = {}
        for name, payload in resources.items():
            (pack / (name + ".data")).write_bytes(payload)
            files[name] = {"bytes": len(payload), "sha256": sha256(payload).hexdigest()}
        manifest = {"schema": 1, "files": files, "components": components, "placement": placements_match(placement)}
        (pack / "roads.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        read_road_pack(pack, placement)
        pack.rename(output)


def read_road_pack(pack, placement):
    manifest_path = pack / "roads.json"
    if not 0 < manifest_path.stat().st_size < 4096:
        raise ValueError("Invalid converted city road manifest size")
    manifest = json.loads(manifest_path.read_bytes())
    files = manifest["files"]
    if (manifest["schema"] != 1 or manifest["placement"] != placements_match(placement)
            or files.keys() != {*ROAD_RESOURCES, "positions", "paths"}):
        raise ValueError("Converted city roads differ from the chosen placement")
    resources = {}
    for name, identity in files.items():
        path = pack / (name + ".data")
        if not 0 < path.stat().st_size == identity["bytes"] <= 4 * 1024**2:
            raise ValueError(f"Invalid converted city road asset size: {name}")
        payload = path.read_bytes()
        if sha256(payload).hexdigest() != identity["sha256"]:
            raise ValueError(f"Converted city road data changed: {name}")
        resources[name] = payload
    for name, stride in ROAD_RESOURCES.items():
        if len(resources[name]) % stride or len(resources[name]) // stride >= 32767:
            raise ValueError(f"Invalid converted city road data layout: {name}")
    components = manifest["components"]
    node_count = len(resources["RNnd"]) // ROAD_RESOURCES["RNnd"]
    if len(resources["positions"]) != 24 * node_count or sum(components) != node_count:
        raise ValueError("Converted city road graph sizes differ")
    return resources, components


def add_polygons(base, source, link):
    w2 = chunk(base,0x80034150)
    index = bytearray(chunk(w2,0x34151))
    count, = struct.unpack_from("<I",index,4)
    ids = list(struct.unpack_from(f"<{count}H",index,8))
    records, _ = polygons(base)
    free = iter(sorted(set(range(1,2030))-set(ids)-records.keys()))
    added = []
    remapped = {}
    pos = 0
    while pos < len(source):
        aa, bb, key, n = struct.unpack_from("<IIHB", source, pos)
        end = pos + 36 + n * 8
        if (aa, bb) != (11, 11) or n < 3 or end > len(source) or key in remapped:
            raise ValueError("Converted city path polygon bounds")
        new = next(free)
        remapped[key] = new
        row = bytearray(source[pos:end])
        struct.pack_into("<H", row, 8, new)
        added.append((new, bytes(row)))
        pos = end
    # A road can occupy the same horizontal cell as a lower turn of the
    # bridge. Keep the full set of native segment references in each cell.
    connector_ids = {}
    for first in range(0,len(link)-1,8):
        stop = min(len(link)-1,first+8)
        points = link[first:stop+1,:2]
        l,b = points.min(0)-10
        r,t = points.max(0)+10
        key = next(free)
        polygon = [l,b,r,b,r,t,l,t]
        row = struct.pack("<IIHBB6f8f",11,11,key,4,0,l,b,r,t,(l+r)*.5,(b+t)*.5,*polygon)
        added.append((key,row))
        for edge in range(first,stop):
            connector_ids[edge] = key
    raw = chunk(w2,0x34153)
    rows = []
    at = 0
    while at < len(raw):
        key, = struct.unpack_from("<H",raw,at+12)
        end = at + 20 + 2 * raw[at+15]
        if end > len(raw):
            raise ValueError("MW visible list bounds")
        rows.append((key,raw[at:end]))
        at=end
    template=next(row for key,row in rows if key == 2028)
    for key,_ in added:
        row=bytearray(template)
        struct.pack_into("<H",row,12,key)
        row[14]=1
        struct.pack_into("<HHH",row,16,1,key,0)
        rows.append((key,bytes(row)))
    ids = sorted(ids+[key for key,_ in added])
    length = 8+len(ids)*2
    index.extend(bytes(max(0,length-len(index))))
    struct.pack_into("<I",index,4,len(ids))
    struct.pack_into(f"<{len(ids)}H",index,8,*ids)
    changes = {0x34151:bytes(index),
               0x34152:chunk(w2,0x34152)+b"".join(row for _,row in added),
               0x34153:b"".join(row for _,row in sorted(rows))}
    revised=replace_children(w2,changes)
    changes[0x34151]+=bytes((len(w2)-len(revised))%128)
    result=replace_top(base,0x80034150,replace_children(w2,changes))
    return result, remapped, connector_ids


def insert(native, undercover, placement, connection):
    resources, components = convert_road_resources(undercover, placement)
    return insert_converted(native, resources, components, placement, connection)


def insert_converted(native, resources, components, placement, connection):
    base = chunk(native,0x3b800)
    mt = registry(base)
    base_pos, _, base_stats = read_graph(native)
    n0,s0,p0,r0 = (mt[x]["count"] for x in ("RNnd","RNsg","RNpf","RNrd"))
    nu,su,pu,ru = (len(resources[tag]) // stride for tag, stride in ROAD_RESOURCES.items())
    uc_pos = np.frombuffer(resources["positions"], dtype="<f8").reshape(nu, 3)
    uc_edges = np.ndarray((su, 2), dtype="<u2", buffer=resources["RNsg"], strides=(22, 2)).astype(int)
    if not np.isfinite(uc_pos).all() or np.any(uc_edges >= nu):
        raise ValueError("Invalid converted city road node or edge")
    link = np.empty((0, 3))
    if connection is not None:
        route = np.asarray(connection["route"])
        link = np.vstack((route[0:-1:4], route[-1]))
    existing, poly_keys, link_keys = add_polygons(native, resources["paths"], link)
    poly,buckets=polygons(existing)
    nodes = bytearray(mt["RNnd"]["data"] + resources["RNnd"])
    edges = bytearray(mt["RNsg"]["data"] + resources["RNsg"])
    for i in range(nu):
        at=(n0+i)*32
        struct.pack_into("<H",nodes,at+12,n0+i)
        pr,degree=struct.unpack_from("<hB",nodes,at+14)
        if pr>=0:
            if pr>=pu: raise ValueError("TCB lane profile range")
            struct.pack_into("<h",nodes,at+14,p0+pr)
        for j in range(degree):
            off=at+18+j*2
            ordinal,=struct.unpack_from("<H",nodes,off)
            struct.pack_into("<H",nodes,off,ordinal+s0)
    for i,(a,b) in enumerate(uc_edges):
        at=(s0+i)*22
        struct.pack_into("<HH",edges,at,n0+a,n0+b)
        r,=struct.unpack_from("<h",edges,at+6)
        if r>=0:
            if r>=ru: raise ValueError("TCB road classification range")
            struct.pack_into("<h",edges,at+6,r0+r)
        struct.pack_into("<H",edges,at+8,s0+i)

    a,b = placement["bridgeNode"],n0+placement["ucNode"]
    positions=physics_axes(link)
    # CARP endpoints retain the game's canonical node coordinates. The
    # measured surface differs from those float coordinates by micrometres.
    profiles = mt["RNpf"]["data"] + resources["RNpf"]
    roads = mt["RNrd"]["data"] + resources["RNrd"]
    chain, interior = [], []
    if len(link):
        positions[0],positions[-1]=base_pos[a],uc_pos[placement["ucNode"]]
        interior=list(range(n0+nu,n0+nu+len(positions)-2))
        chain=[a,*interior,b]
        profile_template=796
        profile=mt["RNpf"]["data"][64*profile_template:64*(profile_template+1)]
        if profile[:2]!=b"\x02\x01" or any(v&15!=1 for v in struct.unpack_from("<2I",profile,4)):
            raise ValueError("Connector lane profile template")
        profile_index=p0+pu
        first_edge=s0+su
        for i,pos in enumerate(positions[1:-1],1):
            nodes.extend(struct.pack("<3fHHBB7H",*pos,chain[i],profile_index,2,0,
                                     first_edge+i-1,first_edge+i,*([65535]*5)))
        for i,node in ((0,a),(len(chain)-2,b)):
            at=node*32
            degree=nodes[at+16]
            if not 1<=degree<7:
                raise ValueError("Connector endpoint full")
            struct.pack_into("<H",nodes,at+18+2*degree,first_edge+i)
            nodes[at+16]=degree+1
        for i,(pa,pb) in enumerate(zip(positions,positions[1:])):
            length=np.linalg.norm(pb-pa)
            direction=np.round(127*(pb-pa)/length).astype(int)
            native_length=round(length*65.536)
            handle=round(length*131.072/3)
            edges.extend(struct.pack("<8H6b",chain[i],chain[i+1],native_length,r0+ru,
                                     first_edge+i,0,handle,handle,*-direction,*direction))
        cls = mt["RNrd"]["data"]
        sample = next((cls[i:i+8] for i in range(0,len(cls),8) if cls[i+4]==255),None)
        if sample is None:
            raise ValueError("Connector road class template")
        profiles += profile
        roads += sample
    nc,sc,pc,rc=len(nodes)//32,len(edges)//22,len(profiles)//64,len(roads)//8
    if max(nc,sc,pc,rc)>=32767:
        raise ValueError("Native signed road ordinal budget")
    h=bytearray(mt["RNhd"]["data"])
    struct.pack_into("<HHH",h,0,pc,nc,sc)
    struct.pack_into("<H",h,8,rc)
    grid=bytearray(mt["CGrd"]["data"])
    ox,_,oz = struct.unpack_from("<3f",grid)
    step,_,rows,cols=struct.unpack_from("<ffII",grid,16)
    if step!=64:
        raise ValueError("Unexpected W2C cost cell size")
    all_pos=np.concatenate((base_pos,uc_pos,positions[1:-1]))
    offset_x=max(0,math.ceil((ox-all_pos[:,0].min())/step))
    offset_z=max(0,math.ceil((oz-all_pos[:,2].min())/step))
    ox,oz=ox-offset_x*step,oz-offset_z*step
    struct.pack_into("<f",grid,0,ox)
    struct.pack_into("<f",grid,8,oz)
    cx=max(cols+offset_x,math.floor((all_pos[:,0].max()-ox)/step)+1)
    cz=max(rows+offset_z,math.floor((all_pos[:,2].max()-oz)/step)+1)
    struct.pack_into("<II",grid,24,cz,cx)
    cells={}
    for cell,_,row in cost_rows(mt["CGcn"]["data"]):
        z,x=divmod(cell,cols)
        idx=(z+offset_z)*cx+x+offset_x
        preserved=bytearray(row)
        struct.pack_into("<I",preserved,4,idx)
        cells[idx]=preserved
    added=defaultdict(lambda:(set(),set()))
    allowed=set(poly_keys.values())
    graph_edges=np.concatenate((uc_edges+n0,np.column_stack((chain[:-1],chain[1:])).astype(int)))
    unmatched=[]
    for i,(p,q) in enumerate(all_pos[graph_edges]):
        sampled=math.ceil(np.linalg.norm((q-p)[[0,2]])/24)
        matched=False
        for x,_,z in np.linspace(p,q,max(2,sampled+1)):
            key=math.floor((z-oz)/step)*cx+math.floor((x-ox)/step)
            hits=[link_keys[i-su]] if i>=su else [
                a for a in buckets.get((math.floor(z/256),math.floor(-x/256)),()) if a in allowed
                and inside(poly[a][1],z,-x)]
            if hits:
                added[key][0].update(hits)
                added[key][1].add(s0+i)
                matched=True
        if not matched:
            unmatched.append(s0+i)
    for key,(paths,segments) in added.items():
        if key in cells:
            row=cells[key]
            old_n,old_s=row[8],row[11]
            old_pairs={struct.unpack_from("<HH",row,20+4*i) for i in range(old_n)}
            old_refs=set(struct.unpack_from(f"<{old_s}I",row,20+4*old_n))
            paths-=set(pid for _,pid in old_pairs)
            new_pairs=sorted(old_pairs|{(0,p) for p in paths})
            new_refs=sorted(old_refs|segments)
        else:
            new_pairs=sorted((0,p) for p in paths)
            new_refs=sorted(segments)
        nr,ns=len(new_pairs),len(new_refs)
        if max(nr,ns)>255:
            raise ValueError("TCB cost cell capacity")
        size=4*nr
        cells[key]=struct.pack("<II4B4H",0,key,nr,0,0,ns,0,size,size,size)+b"".join(
            struct.pack("<HH",*p) for p in new_pairs)+struct.pack(f"<{ns}I",*new_refs)
    tables={"RNnd":(nodes,nc),"RNsg":(edges,sc),"RNpf":(profiles,pc),"RNrd":(roads,rc),
            "RNhd":(h,1),"CGrd":(grid,1),"CGcn":(b"".join(cells[k] for k in sorted(cells)),len(cells))}
    out=bytearray(base[:264])
    for key in ORDER:
        payload,count=tables[key]
        align8(out)
        at=mt[key]["pos"]
        struct.pack_into("<III",out,at+4,len(payload)<<8|2,count,len(out)-at)
        out.extend(payload)
    out.extend(bytes((len(base)-len(out))%128))
    result=replace_top(existing,0x3b800,bytes(out))
    _,_,stats=read_graph(result)
    if connection is None and sorted(stats["component_sizes"]) != sorted(base_stats["component_sizes"] + components):
        raise ValueError("Detached native road components changed")
    if connection is not None and stats["component_sizes"][0] != base_stats["component_sizes"][0] + nu + len(interior):
        raise ValueError("TCB and the main W2C road graph did not join")
    return result,dict(graph=stats, bridgeNode=a, ucLandingNode=b,
                       addedBridgeSections=max(0,len(chain)-1), addedPolygons=len(poly_keys)+len(set(link_keys.values())),
                       roadSegmentsWithoutCostPolygon=unmatched, trafficRuntimeAccepted=False)


if __name__=="__main__":
    import sys

    p=argparse.ArgumentParser(description=__doc__)
    if len(sys.argv) > 1 and sys.argv[1] == "pack-roads":
        for key in ("undercover", "placement", "output"):
            p.add_argument(key, type=Path)
        a = p.parse_args(sys.argv[2:])
        write_road_pack(a.undercover.read_bytes(), json.loads(a.placement.read_bytes()), a.output)
        sys.exit()
    for key in ("base","undercover","placement","connector","output"):
        p.add_argument(key,type=Path)
    p.add_argument("--preconverted", action="store_true")
    a=p.parse_args()
    placement = json.loads(a.placement.read_bytes())
    connection = json.loads(a.connector.read_bytes())
    native = a.base.read_bytes()
    if a.preconverted:
        resources, components = read_road_pack(a.undercover, placement)
        result, report = insert_converted(native, resources, components, placement, connection)
    else:
        result, report = insert(native, a.undercover.read_bytes(), placement, connection)
    with a.output.open("xb") as f:
        f.write(result)
    report.update(baseSha256=digest(a.base),sha256=digest(a.output))
    a.output.with_suffix(".json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print(json.dumps({**report,"roadSegmentsWithoutCostPolygon":len(report["roadSegmentsWithoutCostPolygon"])}))
