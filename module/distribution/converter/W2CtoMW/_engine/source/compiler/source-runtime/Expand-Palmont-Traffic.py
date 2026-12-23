"""Extend the verified local Palmont traffic trial across the non-MW road area.

This writes only the isolated lab L2RA. It retains Rockport's accepted cells,
the W2C road graph, and the existing 92 Palmont polygon identifiers.
"""
from __future__ import annotations

import hashlib
import importlib.util
import json
import math
import struct
from collections import defaultdict
from pathlib import Path

from calculate_port import chunk, read_graph

ROOT = Path(__file__).resolve().parents[2]
LAB = ROOT / "World2MW/sandbox/Game/TRACKS/L2RA.BUN"
WORLD = Path(r"C:\Program Files (x86)\NFS World\Game\Data\Tracks\L5RA.BUN")
LOCAL_REPORT = ROOT / "World2MW/evidence/traffic-palmont-zone.json"
REPORT = ROOT / "World2MW/evidence/traffic-palmont-expanded.json"
EXPECTED = "3F9C7D78B96ED37A7FB767C3A81EE014A09DB6A202BD3BF685605C8C08529975"
ROCKPORT_LEFT = -1404.353515625
GRID_X, GRID_Y = -13760.0, -13376.0
GRID_ROWS, GRID_COLS = 288, 256
BUCKET = 256.0

spec = importlib.util.spec_from_file_location("grid_trial", Path(__file__).with_name("Stage-Palmont-Grid-Trial.py"))
grid_trial = importlib.util.module_from_spec(spec)
spec.loader.exec_module(grid_trial)


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def polygons():
    data = chunk(chunk(WORLD.read_bytes(), 0x80034150), 0x34152)
    result = {}
    at = 0
    while at + 48 <= len(data) and struct.unpack_from("<II", data, at) == (0, 0):
        pid, count = struct.unpack_from("<HB", data, at + 8)
        end = at + 48 + count * 8
        if count < 3 or end > len(data) or pid in result:
            raise ValueError("invalid World polygon")
        left, bottom, right, top = struct.unpack_from("<4f", data, at + 24)
        left -= 6016.0
        right -= 6016.0
        if left < ROCKPORT_LEFT:
            row = bytearray(data[at:at + 12] + data[at + 24:end])
            struct.pack_into('<II',row,0,11,11) # MW serialized list links; original W2C stores null runtime pointers
            for pos in range(12, len(row), 8):
                x, y = struct.unpack_from("<ff", row, pos)
                struct.pack_into("<ff", row, pos, x - 6016.0, y + 546.0)
            points = [struct.unpack_from("<ff", row, pos) for pos in range(36, len(row), 8)]
            result[pid] = (row, (left, bottom + 546.0, right, top + 546.0), points)
        at = end
    if at != len(data):
        raise ValueError("unparsed World polygon bytes")
    return result


def inside(points, x, y):
    hit = False
    for (ax, ay), (bx, by) in zip(points, points[1:] + points[:1]):
        if (ay > y) != (by > y) and x < (bx - ax) * (y - ay) / (by - ay) + ax:
            hit = not hit
    return hit


def cost_rows(data: bytes):
    rows = []
    at = 0
    while at < len(data):
        if at + 20 > len(data):
            raise ValueError("short cost cell")
        cell = struct.unpack_from("<I", data, at + 4)[0]
        nr, ns = data[at + 8], data[at + 11]
        end = at + 20 + 4 * (nr + ns)
        if end > len(data):
            raise ValueError("invalid cost cell size")
        pairs = {struct.unpack_from("<HH", data, at + 20 + 4 * i) for i in range(nr)}
        rows.append((cell, pairs, data[at:end]))
        at = end
    return rows


def main():
    original = LAB.read_bytes()
    if sha(original) != EXPECTED:
        raise ValueError("lab traffic state differs from the verified 800m trial")
    current = json.loads(LOCAL_REPORT.read_text(encoding="utf-8"))
    mapping = {int(k): int(v) for k, v in current["mapping"].items()}
    source = polygons()
    if not set(mapping) <= set(source):
        raise ValueError("existing Palmont polygons are outside expansion")

    parent = chunk(original, 0x80034150)
    old_index = chunk(parent, 0x34151)
    listed = struct.unpack_from("<I", old_index, 4)[0]
    id_list = struct.unpack_from("<" + "H" * listed, old_index, 8)
    ids = set(id_list)
    if not set(mapping.values()) <= ids:
        raise ValueError("local polygon identifiers missing")
    old_paths = chunk(parent, 0x34152)
    path_ids = set()
    at = 0
    while at + 36 <= len(old_paths) and struct.unpack_from("<II", old_paths, at) == (11, 11):
        pid, count = struct.unpack_from("<HB", old_paths, at + 8)
        path_ids.add(pid)
        at += 36 + 8 * count
    if at != len(old_paths):
        raise ValueError("unparsed existing path polygons")
    free = (i for i in range(1, 2030) if i not in ids and i not in path_ids)
    added = sorted(set(source) - set(mapping))
    for old in added:
        mapping[old] = next(free)
    if len(set(mapping.values())) != len(mapping):
        raise ValueError("duplicate polygon identifiers")

    new_index = bytearray(old_index)
    required = 8 + 2 * (listed + len(added))
    if len(new_index) < required:
        new_index.extend(b"\0" * (required - len(new_index)))
    struct.pack_into("<I", new_index, 4, listed + len(added))
    struct.pack_into("<" + "H" * (listed + len(added)), new_index, 8,
                     *sorted((*id_list, *(mapping[old] for old in added))))
    new_paths = bytearray(old_paths)
    for old in added:
        row = bytearray(source[old][0])
        struct.pack_into("<H", row, 8, mapping[old])
        new_paths.extend(row)

    old_links = chunk(parent, 0x34153)
    link_rows = []
    at = 0
    while at < len(old_links):
        pid, max_links = struct.unpack_from("<HB", old_links, at + 12)[0], old_links[at + 15]
        end = at + 20 + 2 * max_links
        if end > len(old_links):
            raise ValueError("invalid path link record")
        link_rows.append((pid, old_links[at:end]))
        at = end
    template = next(row for pid, row in link_rows if pid == 2028)
    for old in added:
        pid = mapping[old]
        row = bytearray(template)
        struct.pack_into("<H", row, 12, pid)
        row[14] = 1
        struct.pack_into("<H", row, 16, 1)
        struct.pack_into("<H", row, 18, pid)
        struct.pack_into("<H", row, 20, 0)
        link_rows.append((pid, bytes(row)))
    new_links = b"".join(row for _, row in sorted(link_rows))
    changes = {0x34151: bytes(new_index), 0x34152: bytes(new_paths), 0x34153: new_links}
    revised = grid_trial.replace_children(parent, changes)
    new_index.extend(b"\0" * ((-(len(revised) - len(parent))) % 128))
    changes[0x34151] = bytes(new_index)
    revised = grid_trial.replace_children(parent, changes)
    if (len(revised) - len(parent)) % 128:
        raise ValueError("path chunk alignment failed")

    buckets = defaultdict(list)
    for old, (_, bbox, _) in source.items():
        left, bottom, right, top = bbox
        for bx in range(math.floor(left / BUCKET), math.floor(right / BUCKET) + 1):
            for by in range(math.floor(bottom / BUCKET), math.floor(top / BUCKET) + 1):
                buckets[bx, by].append(old)
    positions, edges, _ = read_graph(original)
    cells = defaultdict(lambda: [set(), set()])
    matched_segments = set()
    for sid, (a, b) in enumerate(edges):
        ax, ay = positions[a, 2], -positions[a, 0]
        bx, by = positions[b, 2], -positions[b, 0]
        if min(ax, bx) >= ROCKPORT_LEFT:
            continue
        steps = max(1, math.ceil(math.hypot(bx - ax, by - ay) / 24))
        for step in range(steps + 1):
            fraction = step / steps
            x, y = ax + (bx - ax) * fraction, ay + (by - ay) * fraction
            hits = []
            for old in buckets.get((math.floor(x / BUCKET), math.floor(y / BUCKET)), ()):
                _, (left, bottom, right, top), points = source[old]
                if left <= x <= right and bottom <= y <= top and inside(points, x, y):
                    hits.append(mapping[old])
            if not hits:
                continue
            ix = math.floor((-y - GRID_X) / 64)
            iy = math.floor((x - GRID_Y) / 64)
            if not (0 <= ix < GRID_COLS and 0 <= iy < GRID_ROWS):
                raise ValueError("Palmont road outside cost grid")
            segs, refs = cells[iy * GRID_COLS + ix]
            segs.add(sid)
            refs.update(hits)
            matched_segments.add(sid)

    graph = chunk(original, 0x3B800)
    tables = grid_trial.registry(graph)
    old_cost = cost_rows(tables["CGcn"]["data"])
    if len(old_cost) != tables["CGcn"]["count"]:
        raise ValueError("old cost cell count differs from registry")
    local_ids = set(current["mapping"].values())
    stock = [(cell, row) for cell, pairs, row in old_cost if not any(pid in local_ids for _, pid in pairs)]
    stock_cells = {cell for cell, _ in stock}
    overlap = stock_cells & set(cells)
    generated = []
    for cell, (segs, refs) in sorted(cells.items()):
        if cell in overlap:
            continue
        if len(segs) > 255 or len(refs) > 255:
            raise ValueError(f"cost cell {cell} exceeds byte-sized counts")
        pairs = b"".join(struct.pack("<HH", 0, pid) for pid in sorted(refs))
        row = (struct.pack("<II4B4H", 0, cell, len(refs), 0, 0, len(segs), 0,
                           len(pairs), len(pairs), len(pairs))
               + pairs + struct.pack("<" + "I" * len(segs), *sorted(segs)))
        generated.append((cell, row))
    all_rows = sorted(stock + generated)
    if len({cell for cell, _ in all_rows}) != len(all_rows):
        raise ValueError("duplicate cost cell")
    cost_blob = b"".join(row for _, row in all_rows)
    rebuilt = bytearray(graph[:264])
    for tag in ("CGcn", "CGrd", "RNhd", "RNnd", "RNpf", "RNrd", "RNsg"):
        rebuilt.extend(b"\0" * ((8 - len(rebuilt)) % 16))
        old = tables[tag]
        content = cost_blob if tag == "CGcn" else old["data"]
        count = len(all_rows) if tag == "CGcn" else old["count"]
        start = len(rebuilt)
        rebuilt.extend(content)
        struct.pack_into("<III", rebuilt, old["pos"] + 4,
                         (len(content) << 8) | 2, count, start - old["pos"])
    rebuilt.extend(b"\0" * ((len(graph) - len(rebuilt)) % 128))
    output = grid_trial.replace_top(original, 0x80034150, revised)
    output = grid_trial.replace_top(output, 0x3B800, bytes(rebuilt))
    read_graph(output)
    if len(cost_rows(grid_trial.registry(chunk(output, 0x3B800))["CGcn"]["data"])) != len(all_rows):
        raise ValueError("serialized cost grid failed to parse")

    report = {
        "source_sha256": sha(WORLD.read_bytes()),
        "before_sha256": sha(original), "after_sha256": sha(output),
        "selection": "World polygons with translated left edge west of Rockport road minimum",
        "rockport_road_minimum_x": ROCKPORT_LEFT,
        "source_polygons": len(source), "existing_palmont_polygons": len(current["mapping"]),
        "new_palmont_polygons": len(added), "old_cost_cells": len(old_cost),
        "retained_rockport_cells": len(stock), "new_palmont_cells": len(generated),
        "boundary_overlap_cells_retained_stock": len(overlap),
        "palmont_road_segments_matched": len(matched_segments),
        "new_cost_cells": len(all_rows), "new_path_index_entries": listed + len(added),
    }
    if len(source) < 350 or len(generated) <= current["cost_cells"]:
        raise ValueError("expanded coverage is smaller than local trial")
    LAB.write_bytes(output)
    REPORT.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
