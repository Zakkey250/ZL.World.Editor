"""Isolated Palmont traffic trial: one native polygon and local CGcn cells.

This is intentionally limited to the road around Probe Point0. No production
files are touched, and no success is claimed until moving cars are seen.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import struct
from collections import defaultdict
from pathlib import Path

from calculate_port import chunk, read_graph, walk

ROOT = Path(__file__).resolve().parents[2]
LAB = ROOT / "World2MW/sandbox/Game/TRACKS/L2RA.BUN"
WORLD = Path(r"C:\Program Files (x86)\NFS World\Game\Data\Tracks\L5RA.BUN")
REPORT = ROOT / "World2MW/evidence/traffic-palmont-grid-trial.json"
HYBRID_HASH = "7302D01ECAD391B4CC93AC6520643D511A754D59E8C4B0DCC96F06B7BB96C959"
ORIGIN_X, ORIGIN_Y = -13760., -13376.
ROWS, COLS = 288, 256
TARGET_POLYGON = 3036
MAPPED_POLYGON = 1500


def registry(blob: bytes) -> dict:
    result = {}
    marker = blob.find(b"PRAC", 0, 128)
    for pos in range(marker + 16, marker + 16 + 16*128, 16):
        if blob[pos:pos+4] == b"\xaa"*4:
            break
        tag = blob[pos:pos+4][::-1].decode("latin1")
        if tag not in ("CGcn","CGrd","RNhd","RNnd","RNpf","RNrd","RNsg"):
            continue
        packed, count, relative = struct.unpack_from("<III", blob, pos+4)
        start=pos+relative
        size=packed>>8
        if packed&255 != 2 or start+size>len(blob):
            raise ValueError(f"invalid CARP table {tag}")
        result[tag]=dict(pos=pos,count=count,data=blob[start:start+size])
    if len(result)!=7:
        raise ValueError("incomplete MW CARP registry")
    return result


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def replace_top(data: bytes, kind: int, body: bytes) -> bytes:
    matches = [(s, e) for k, s, e in walk(data) if k == kind]
    if len(matches) != 1:
        raise ValueError(f"expected one top chunk {kind:08x}")
    start, end = matches[0]
    return data[:start-8] + struct.pack("<II", kind, len(body)) + body + data[end:]


def replace_children(parent: bytes, changes: dict[int, bytes]) -> bytes:
    result = bytearray()
    found = set()
    for kind, start, end in walk(parent):
        body = changes.get(kind, parent[start:end])
        result += struct.pack("<II", kind, len(body)) + body
        if kind in changes:
            found.add(kind)
    if found != set(changes):
        raise ValueError(f"missing nested chunks {set(changes)-found}")
    return bytes(result)


def world_polygon(mapped_id: int) -> tuple[bytes, tuple[float, float, float, float]]:
    p = chunk(chunk(WORLD.read_bytes(), 0x80034150), 0x34152)
    off = 0
    while off + 48 <= len(p):
        version = struct.unpack_from("<II", p, off)
        if version != (11, 11):
            break
        pid, count = struct.unpack_from("<HB", p, off + 8)
        end = off + 48 + count * 8
        if count < 3 or count > 512 or end > len(p):
            break
        if pid == TARGET_POLYGON:
            row = bytearray(p[off:off + 12] + p[off + 24:end])
            struct.pack_into("<H", row, 8, mapped_id)
            for pos in range(12, len(row), 8):
                x, y = struct.unpack_from("<ff", row, pos)
                struct.pack_into("<ff", row, pos, x - 6016., y + 546.)
            bbox = struct.unpack_from("<4f", row, 12)
            if not (bbox[0] < -2532.02 < bbox[2] and bbox[1] < 210.33 < bbox[3]):
                raise ValueError("target polygon does not cover Palmont probe")
            return bytes(row), bbox
        off = end
    raise ValueError("target World polygon missing")


def main() -> None:
    parser=argparse.ArgumentParser()
    parser.add_argument('--mode',choices=('polygon-only','grid-only','both','both-link','index-only','path-only','padding-only','inplace','inplace-link','inplace-index-only','inplace-path-only','inplace-tiny','inplace-shift'),default='both')
    parser.add_argument('--dx',type=float,default=0.)
    parser.add_argument('--dy',type=float,default=0.)
    parser.add_argument('--grid-ref-id',type=int)
    args=parser.parse_args()
    mode=args.mode
    data = LAB.read_bytes()
    if sha(data) != HYBRID_HASH:
        raise ValueError("lab is not the verified hybrid trial")
    selected_id=2028 if mode.startswith('inplace') else MAPPED_POLYGON
    polygon, bbox = world_polygon(selected_id)
    parent = chunk(data, 0x80034150)
    if mode in ('inplace-tiny','inplace-shift'):
        paths=bytearray(chunk(parent,0x34152))
        cursor=0
        while cursor+36<=len(paths) and struct.unpack_from('<II',paths,cursor)==(11,11):
            pid,n=struct.unpack_from('<HH',paths,cursor+8)
            if pid==2028:
                old=struct.unpack_from('<f',paths,cursor+12)[0]
                if mode=='inplace-tiny':
                    struct.pack_into('<f',paths,cursor+12,old+0.001)
                else:
                    for pos in range(cursor+12,cursor+36+8*n,8):
                        x,y=struct.unpack_from('<ff',paths,pos)
                        struct.pack_into('<ff',paths,pos,x+args.dx,y+args.dy)
                break
            cursor+=36+8*n
        else:
            raise ValueError('test polygon not found')
        output=replace_top(data,0x80034150,replace_children(parent,{0x34152:bytes(paths)}))
        LAB.write_bytes(output)
        print(json.dumps({'mode':mode,'sha256':sha(output),'old':old,'shift':[args.dx,args.dy]}))
        return
    index = bytearray(chunk(parent, 0x34151))
    listed = struct.unpack_from("<I", index, 4)[0]
    ids = struct.unpack_from("<" + "H" * listed, index, 8)
    if selected_id in ids:
        raise ValueError("polygon index would collide")
    merged_ids=sorted((*ids,selected_id))
    struct.pack_into('<'+'H'*len(merged_ids),index,8,*merged_ids)
    struct.pack_into("<I", index, 4, listed + 1)
    polygons = bytearray(chunk(parent, 0x34152))
    off = 0
    replace_at=None
    while off + 36 <= len(polygons) and struct.unpack_from("<II", polygons, off) == (11, 11):
        if struct.unpack_from('<H',polygons,off+8)[0]==selected_id:
            replace_at=off
        count = polygons[off + 10]
        off += 36 + 8 * count
    if mode.startswith('inplace'):
        if replace_at is None or polygons[replace_at+10] != 9:
            raise ValueError('in-place replacement target missing')
        polygons[replace_at:replace_at+len(polygon)]=polygon
    else:
        polygons[off:off] = polygon
    revised_parent = replace_children(parent, {0x34151: bytes(index), 0x34152: bytes(polygons)})
    if (len(revised_parent) - len(parent)) % 128:
        pad = 128 - ((len(revised_parent) - len(parent)) % 128)
        index += b"\0" * pad
        revised_parent = replace_children(parent, {0x34151: bytes(index), 0x34152: bytes(polygons)})
    if (len(revised_parent) - len(parent)) % 128:
        raise ValueError("path parent alignment failed")
    if mode == 'both-link':
        links=bytearray(chunk(parent,0x34153))
        cursor=0
        insert_at=None
        template=None
        while cursor < len(links):
            pid=struct.unpack_from('<H',links,cursor+12)[0]
            maximum=links[cursor+15]
            size=20+2*maximum
            if pid == 2028:
                template=bytearray(links[cursor:cursor+size])
            if insert_at is None and pid > MAPPED_POLYGON:
                insert_at=cursor
            cursor+=size
        if template is None or cursor != len(links):
            raise ValueError('connectivity template invalid')
        if insert_at is None: insert_at=len(links)
        struct.pack_into('<H',template,12,MAPPED_POLYGON)
        template[14]=1
        struct.pack_into('<H',template,16,1)
        struct.pack_into('<H',template,18,MAPPED_POLYGON)
        struct.pack_into('<H',template,20,0)
        links[insert_at:insert_at]=template
        with_link=replace_children(parent,{0x34151:bytes(index),0x34152:bytes(polygons),0x34153:bytes(links)})
        index+=b'\0'*((-((len(with_link)-len(parent))%128))%128)
        revised_parent=replace_children(parent,{0x34151:bytes(index),0x34152:bytes(polygons),0x34153:bytes(links)})
        if (len(revised_parent)-len(parent))%128:
            raise ValueError('connectivity parent alignment failed')
    if mode == 'inplace-link':
        links=bytearray(chunk(parent,0x34153))
        cursor=0
        while cursor < len(links):
            pid=struct.unpack_from('<H',links,cursor+12)[0]
            maximum=links[cursor+15]
            if pid==selected_id:
                links[cursor+14]=1
                struct.pack_into('<H',links,cursor+16,1)
                struct.pack_into('<H',links,cursor+20,0)
                break
            cursor+=20+2*maximum
        else:
            raise ValueError('in-place connectivity record missing')
        revised_parent=replace_children(parent,{0x34151:bytes(index),0x34152:bytes(polygons),0x34153:bytes(links)})

    graph = chunk(data, 0x3B800)
    tables = registry(graph)
    old_grid = tables["CGrd"]["data"]
    old_columns = struct.unpack_from("<I", old_grid, 28)[0]
    old_origin_x, _, old_origin_y = struct.unpack_from("<3f", old_grid)
    if old_columns != 92:
        raise ValueError("unexpected source grid")
    records = tables["CGcn"]["data"]
    grid_rows = []
    off = 0
    while off < len(records):
        field0, cell = struct.unpack_from("<II", records, off)
        refs, segs = records[off+8], records[off+11]
        size = 20+4*(refs+segs)
        raw_x = old_origin_x + (cell % old_columns)*64
        raw_y = old_origin_y + (cell // old_columns)*64
        nx = round((raw_x-ORIGIN_X)/64)
        ny = round((raw_y-ORIGIN_Y)/64)
        if not (0 <= nx < COLS and 0 <= ny < ROWS):
            raise ValueError("old grid cell falls outside new grid")
        copy = bytearray(records[off:off+size])
        struct.pack_into("<I", copy, 4, ny*COLS+nx)
        grid_rows.append((ny*COLS+nx, bytes(copy)))
        off += size
    if off != len(records) or len(grid_rows) != tables["CGcn"]["count"]:
        raise ValueError("old CGcn did not parse completely")

    positions, edges, graph_info = read_graph(data)
    cells: dict[int, set[int]] = defaultdict(set)
    for seg_id, (a, b) in enumerate(edges):
        ax, ay = positions[a, 0], positions[a, 2]
        bx, by = positions[b, 0], positions[b, 2]
        distance = math.hypot(bx-ax, by-ay)
        for step in range(max(1, math.ceil(distance/24))+1):
            frac=step/max(1,math.ceil(distance/24))
            rx=ax+(bx-ax)*frac
            ry=ay+(by-ay)*frac
            if not (bbox[0] <= ry <= bbox[2] and bbox[1] <= -rx <= bbox[3]):
                continue
            ix=math.floor((rx-ORIGIN_X)/64)
            iy=math.floor((ry-ORIGIN_Y)/64)
            if 0 <= ix < COLS and 0 <= iy < ROWS:
                cells[iy*COLS+ix].add(seg_id)
    old_cell_ids = {item[0] for item in grid_rows}
    if old_cell_ids.intersection(cells):
        raise ValueError("test polygon overlaps stock cost cells")
    synthetic = []
    for cell, segments in sorted(cells.items()):
        if len(segments)>255:
            raise ValueError("too many local road segments")
        refs=1
        entry = (struct.pack("<II4B4H", 0, cell, refs, 0, 0, len(segments),
                             0, 4, 4, 4)
                 + struct.pack("<HH", 0, selected_id if args.grid_ref_id is None else args.grid_ref_id)
                 + struct.pack("<"+"I"*len(segments), *sorted(segments)))
        synthetic.append((cell,entry))
    if not synthetic:
        raise ValueError("no W2C road segments near target polygon")
    all_rows = sorted(grid_rows + synthetic)
    all_grid = b"".join(row for _, row in all_rows)
    new_grid=bytearray(old_grid)
    struct.pack_into("<f",new_grid,0,ORIGIN_X)
    struct.pack_into("<f",new_grid,8,ORIGIN_Y)
    struct.pack_into("<II",new_grid,24,ROWS,COLS)

    # Repack the two affected CARP arena tables; all road tables remain unchanged.
    order=("CGcn","CGrd","RNhd","RNnd","RNpf","RNrd","RNsg")
    blob=bytearray(graph[:264])
    for tag in order:
        blob += b"\0" * ((8-len(blob))%16)
        original=tables[tag]
        contents = all_grid if tag=="CGcn" else bytes(new_grid) if tag=="CGrd" else original["data"]
        count = len(all_rows) if tag=="CGcn" else original["count"]
        start=len(blob)
        blob += contents
        struct.pack_into("<III",blob,original["pos"]+4,(len(contents)<<8)|2,count,start-original["pos"])
    blob += b"\0" * ((len(graph)-len(blob))%128)
    if len(blob)%128 != len(graph)%128:
        raise ValueError("CARP tail alignment failed")
    if mode == 'inplace-index-only':
        chosen_parent=replace_children(parent,{0x34151:bytes(index)})
    elif mode == 'inplace-path-only':
        chosen_parent=replace_children(parent,{0x34152:bytes(polygons)})
    elif mode == 'padding-only':
        chosen_parent=replace_children(parent,{0x34152:chunk(parent,0x34152)+b'\0'*128})
    elif mode == 'index-only':
        index_only=bytearray(index)
        index_only += b'\0' * ((-((len(index_only)-len(chunk(parent,0x34151))) % 128)) % 128)
        chosen_parent=replace_children(parent,{0x34151:bytes(index_only)})
    elif mode == 'path-only':
        path_pad=b'\0' * ((-((len(polygons)-len(chunk(parent,0x34152))) % 128)) % 128)
        chosen_parent=replace_children(parent,{0x34152:bytes(polygons),0x34151:bytes(chunk(parent,0x34151))+path_pad})
    else:
        chosen_parent=revised_parent
    output=replace_top(data,0x80034150,chosen_parent) if mode in ('polygon-only','both','both-link','index-only','path-only','padding-only','inplace','inplace-link','inplace-index-only','inplace-path-only') else data
    output=replace_top(output,0x3B800,bytes(blob)) if mode in ('grid-only','both','both-link','inplace','inplace-link') else output
    read_graph(output)
    LAB.write_bytes(output)
    report=dict(mode=mode,sha256=sha(output),
                source_polygon=TARGET_POLYGON,mapped_polygon=selected_id,grid_ref_id=selected_id if args.grid_ref_id is None else args.grid_ref_id,bbox=bbox,added_cost_cells=len(synthetic),
                affected_road_segments=len(set().union(*cells.values())),
                grid_origin=(ORIGIN_X,ORIGIN_Y),grid_shape=(ROWS,COLS),
                old_cost_records=len(grid_rows),new_cost_records=len(all_rows),
                path_index_count=listed+1)
    REPORT.write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    print(REPORT.read_text())


if __name__ == "__main__":
    main()
