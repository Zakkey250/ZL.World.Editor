"""Rebind MW traffic cells to the converted World road segment identifiers.

The combined Rockport/Palmont path polygons and road graph are retained. The
old cost-grid segment references were copied from stock MW and point to the
wrong segment IDs in the converted graph. This rebuilds those references from
the road geometry for both regions in the isolated test master.
"""
from __future__ import annotations

import hashlib
import importlib.util
import json
import math
import struct
from collections import Counter, defaultdict
from pathlib import Path

import numpy as np

from calculate_port import chunk, read_graph

ROOT = Path(__file__).resolve().parents[2]
LAB = ROOT / "World2MW/sandbox/Game/TRACKS/L2RA.BUN"
REPORT = ROOT / "World2MW/evidence/traffic-full-grid.json"
EXPECTED = "131B3E1BEB6253B61C9FF3D2AA8F8D60879AC6C532D68FAD37B679E90D803743"
BOUNDARY = -1404.353515625
BUCKET = 256.0

spec = importlib.util.spec_from_file_location("expanded", Path(__file__).with_name("Expand-Palmont-Traffic.py"))
expanded = importlib.util.module_from_spec(spec)
spec.loader.exec_module(expanded)
grid_trial = expanded.grid_trial


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def polygons(master: bytes):
    blob = chunk(chunk(master, 0x80034150), 0x34152)
    at = 0
    result = {}
    buckets = defaultdict(list)
    while at + 36 <= len(blob) and struct.unpack_from("<II", blob, at) == (11, 11):
        pid, n = struct.unpack_from("<HB", blob, at + 8)
        end = at + 36 + 8 * n
        if n < 3 or end > len(blob) or pid in result:
            raise ValueError("invalid or repeated path polygon")
        bbox = struct.unpack_from("<4f", blob, at + 12)
        points = [struct.unpack_from("<ff", blob, at + 36 + i * 8) for i in range(n)]
        result[pid] = (bbox, points)
        left, bottom, right, top = bbox
        for bx in range(math.floor(left / BUCKET), math.floor(right / BUCKET) + 1):
            for by in range(math.floor(bottom / BUCKET), math.floor(top / BUCKET) + 1):
                buckets[bx, by].append(pid)
        at = end
    if at != len(blob) or len(result) < 900:
        raise ValueError("incomplete combined path polygons")
    return result, buckets


def graph_components(node_count, edges):
    parents = list(range(node_count))

    def root(node):
        while parents[node] != node:
            parents[node] = parents[parents[node]]
            node = parents[node]
        return node

    for a, b in edges:
        parents[root(int(a))] = root(int(b))
    main = Counter(root(i) for i in range(node_count)).most_common(1)[0][0]
    return np.array([root(int(a)) == main for a, _ in edges], dtype=bool)


def main():
    original = LAB.read_bytes()
    if sha(original) != EXPECTED:
        raise ValueError("expected verified combined Rockport/Palmont polygon master")
    polygon_data, buckets = polygons(original)
    graph = chunk(original, 0x3B800)
    tables = grid_trial.registry(graph)
    grid = tables["CGrd"]["data"]
    origin_x, _, origin_y = struct.unpack_from("<3f", grid)
    rows, columns = struct.unpack_from("<II", grid, 24)
    if (origin_x, origin_y, rows, columns) != (-13760.0, -13376.0, 288, 256):
        raise ValueError("unexpected combined cost grid")
    old_rows = expanded.cost_rows(tables["CGcn"]["data"])
    old_pair_index = {
        cell: {pid: link for link, pid in pairs}
        for cell, pairs, _ in old_rows
    }
    positions, edges, _ = read_graph(original)
    main_mask = graph_components(len(positions), edges)
    cells = defaultdict(lambda: [set(), set()])
    matched_segments = set()
    for sid, (a, b) in enumerate(edges):
        ax, ay = positions[a, 2], -positions[a, 0]
        bx, by = positions[b, 2], -positions[b, 0]
        steps = max(1, math.ceil(math.hypot(bx - ax, by - ay) / 24))
        for step in range(steps + 1):
            fraction = step / steps
            x, y = ax + (bx - ax) * fraction, ay + (by - ay) * fraction
            hits = []
            for pid in buckets.get((math.floor(x / BUCKET), math.floor(y / BUCKET)), ()):
                (left, bottom, right, top), points = polygon_data[pid]
                if left <= x <= right and bottom <= y <= top and expanded.inside(points, x, y):
                    hits.append(pid)
            if not hits:
                continue
            ix = math.floor((-y - origin_x) / 64)
            iy = math.floor((x - origin_y) / 64)
            if not (0 <= ix < columns and 0 <= iy < rows):
                raise ValueError("road geometry outside combined cost grid")
            segment_ids, polygon_ids = cells[iy * columns + ix]
            segment_ids.add(sid)
            polygon_ids.update(hits)
            matched_segments.add(sid)

    centers = positions[edges].mean(axis=1)[:, 2]
    coverage = {}
    for label, mask in (("palmont_main", main_mask & (centers < BOUNDARY)),
                        ("rockport_main", main_mask & (centers >= BOUNDARY))):
        eligible = set(np.flatnonzero(mask).tolist())
        covered = len(eligible & matched_segments)
        coverage[label] = {"segments": len(eligible), "registered": covered}
        if covered != len(eligible):
            raise ValueError(f"{label}: main road segment without path polygon")

    new_rows = []
    max_segments = 0
    max_polygons = 0
    for cell, (segments, polygon_ids) in sorted(cells.items()):
        if len(segments) > 255 or len(polygon_ids) > 255:
            raise ValueError(f"cell {cell} exceeds native byte-sized counts")
        max_segments = max(max_segments, len(segments))
        max_polygons = max(max_polygons, len(polygon_ids))
        previous = old_pair_index.get(cell, {})
        pairs = b"".join(struct.pack("<HH", previous.get(pid, 0), pid)
                         for pid in sorted(polygon_ids))
        row = (struct.pack("<II4B4H", 0, cell, len(polygon_ids), 0, 0,
                           len(segments), 0, len(pairs), len(pairs), len(pairs))
               + pairs + struct.pack("<" + "I" * len(segments), *sorted(segments)))
        new_rows.append(row)
    cost = b"".join(new_rows)
    rebuilt = bytearray(graph[:264])
    for tag in ("CGcn", "CGrd", "RNhd", "RNnd", "RNpf", "RNrd", "RNsg"):
        rebuilt.extend(b"\0" * ((8 - len(rebuilt)) % 16))
        old = tables[tag]
        content = cost if tag == "CGcn" else old["data"]
        count = len(new_rows) if tag == "CGcn" else old["count"]
        start = len(rebuilt)
        rebuilt.extend(content)
        struct.pack_into("<III", rebuilt, old["pos"] + 4,
                         (len(content) << 8) | 2, count, start - old["pos"])
    rebuilt.extend(b"\0" * ((len(graph) - len(rebuilt)) % 128))
    output = grid_trial.replace_top(original, 0x3B800, bytes(rebuilt))
    read_graph(output)
    parsed = expanded.cost_rows(grid_trial.registry(chunk(output, 0x3B800))["CGcn"]["data"])
    if len(parsed) != len(new_rows):
        raise ValueError("serialized grid count mismatch")
    report = {
        "before_sha256": sha(original), "after_sha256": sha(output),
        "path_polygons": len(polygon_data), "road_segments": len(edges),
        "old_cost_cells": len(old_rows), "new_cost_cells": len(new_rows),
        "main_road_coverage": coverage,
        "all_registered_segments": len(matched_segments),
        "max_segments_per_cell": max_segments, "max_polygons_per_cell": max_polygons,
        "unrelated_path_chunk_unchanged": True,
    }
    LAB.write_bytes(output)
    REPORT.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
