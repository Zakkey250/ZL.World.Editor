"""Inspect owner-supplied World United collision at the three requested road regions."""

import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import struct

import numpy as np

from collision_compile import directory, geometry
from source_ir import chunks
from world_united_roads import REGIONS, UNITED_WORLD_SHA, WORLD_TO_MW, edges_by_region, fingerprint, read_graph


UNITED_COLLISION_SHA = "20cf1cdfecce7dca239039aab28fba5404017345107668b62d0291919580e776"
STOCK_COLLISION_SHA = "68e4c2e45dbe2ac35a67c026ab8504e10c865a74b418b868a7809afc930268b0"
CELL = 32


def parse_bank(data, *, include_surfaces=False, inactive_wall_groups=()):
    status = Counter()
    floors = defaultdict(list)
    surfaces = defaultdict(list)
    for tag, _, start, end in chunks(data):
        if tag != 0x3B801:
            continue
        try:
            items = directory(memoryview(data)[start:end], allow_unpadded=True)
        except ValueError as error:
            status[f"unparsed bank pack: {error}"] += 1
            continue
        articles = {}
        for (kind, _), (records, count) in items.items():
            if kind != "ci":
                continue
            if len(records) != count * 64:
                raise ValueError("Invalid collision instance stride")
            for index in range(count):
                at = index * 64
                if records[at + 18] & 6:
                    continue
                group, article = struct.unpack_from("<HH", records, at + 24)
                if article not in articles:
                    articles[article] = geometry(items["ca", article][0])
                tri, surface, flags, walls, wall_surface = articles[article]
                x = np.array(struct.unpack_from("<3f", records, at))
                z = np.array(struct.unpack_from("<3f", records, at + 32))
                position = np.array(struct.unpack_from("<3f", records, at + 48))
                basis = np.array([x, np.cross(z, x), z])
                if not np.isfinite(basis).all() or np.max(np.abs(basis @ basis.T - np.eye(3))) >= .015:
                    raise ValueError("Non-rigid collision instance")
                face = (tri - position) @ basis + WORLD_TO_MW
                normal = np.cross(face[:, 1] - face[:, 0], face[:, 2] - face[:, 0])
                length = np.linalg.norm(normal, axis=1)
                floor_mask = (length >= 1e-7) & (np.abs(normal[:, 1]) > (.05 if include_surfaces else .2) * length) & ((flags & 128) == 0)
                face = face[floor_mask]
                face[normal[floor_mask, 1] > 0] = face[normal[floor_mask, 1] > 0][:, [1, 0, 2]]
                wall = (walls - position) @ basis + WORLD_TO_MW
                for part, triangles, hashes in (("floor", face, surface[floor_mask]), ("walls", wall, wall_surface)):
                    if part == "walls" and group in inactive_wall_groups:
                        status["hidden player barrier wall faces"] += len(triangles)
                        continue
                    if not len(triangles):
                        continue
                    lo, hi = triangles[:, :, [2, 0]].min(axis=1), triangles[:, :, [2, 0]].max(axis=1)
                    for region, b in REGIONS.items():
                        inside = ((hi >= b[:2]) & (lo <= b[2:])).all(axis=1)
                        if inside.any():
                            floors[region, part].append(triangles[inside])
                            if include_surfaces:
                                surfaces[region, part].append(hashes[inside])
        status["decoded packs"] += 1
    return {key: (np.concatenate(values), np.concatenate(surfaces[key])) if include_surfaces
            else np.concatenate(values) for key, values in floors.items()}, dict(status)


def points_supported(samples, triangles):
    if not len(triangles):
        return np.zeros(len(samples), dtype=bool)
    p, q, r = triangles[:, :, [0, 2]].transpose(1, 0, 2)
    base = np.floor(triangles[:, :, [0, 2]].min(axis=1) / CELL).astype(int)
    tip = np.floor(triangles[:, :, [0, 2]].max(axis=1) / CELL).astype(int)
    index = defaultdict(list)
    for i, ((x0, z0), (x1, z1)) in enumerate(zip(base, tip)):
        for x in range(x0, x1 + 1):
            for z in range(z0, z1 + 1):
                index[x, z].append(i)
    out = []
    for x, y, z in samples:
        ids = index[tuple(np.floor(np.array([x, z]) / CELL).astype(int))]
        u = q[ids] - p[ids]
        v = r[ids] - p[ids]
        at = np.array([x, z]) - p[ids]
        denom = u[:, 0] * v[:, 1] - u[:, 1] * v[:, 0]
        keep = np.abs(denom) > 1e-8
        m = np.divide(at[:, 0] * v[:, 1] - at[:, 1] * v[:, 0], denom, where=keep, out=np.zeros(len(ids)))
        n = np.divide(u[:, 0] * at[:, 1] - u[:, 1] * at[:, 0], denom, where=keep, out=np.zeros(len(ids)))
        elevations = (triangles[ids, :, 1] * np.column_stack((1 - m - n, m, n))).sum(axis=1)
        out.append(bool(np.any(keep & (m >= -.0001) & (n >= -.0001) & (m + n <= 1.0001)
                               & (np.abs(elevations - y) < 2.))))
    return np.asarray(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("master", "stock_collision", "united_collision", "roads_receipt", "report"):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    source = args.master.read_bytes()
    fingerprint(source, UNITED_WORLD_SHA)
    positions, edges, _ = read_graph(source, 24)
    positions += WORLD_TO_MW
    ids = json.loads(args.roads_receipt.read_bytes())["sourceEdgesRepresented"]
    regions = edges_by_region(positions, edges, ids)
    stock, united = args.stock_collision.read_bytes(), args.united_collision.read_bytes()
    fingerprint(stock, STOCK_COLLISION_SHA)
    fingerprint(united, UNITED_COLLISION_SHA)
    base, base_status = parse_bank(stock)
    incoming, incoming_status = parse_bank(united)
    report = {"stockCollisionSha256": sha256(stock).hexdigest(), "unitedCollisionSha256": sha256(united).hexdigest(),
              "stockPacks": base_status, "unitedPacks": incoming_status, "regions": {}}
    empty = np.empty((0, 3, 3))
    for region, ordinals in regions.items():
        if not ordinals:
            continue
        samples = np.concatenate([np.linspace(a, b, max(2, int(np.linalg.norm(a - b) / 4) + 1))
                                  for a, b in positions[edges[ordinals]]])
        old = points_supported(samples, base.get((region, "floor"), empty))
        new = points_supported(samples, incoming.get((region, "floor"), empty))
        report["regions"][region] = dict(
            sourceEdges=len(ordinals), samples=len(samples), stockFloorSamples=int(old.sum()),
            unitedFloorSamples=int(new.sum()), newlySupportedSamples=int((new & ~old).sum()),
            stockFloorTriangles=len(base.get((region, "floor"), [])),
            unitedFloorTriangles=len(incoming.get((region, "floor"), [])),
            stockWallTriangles=len(base.get((region, "walls"), [])),
            unitedWallTriangles=len(incoming.get((region, "walls"), [])))
    args.report.write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
