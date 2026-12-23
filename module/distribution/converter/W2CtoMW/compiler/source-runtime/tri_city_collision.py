"""Recover UC PC world triangles from CARP's compact Havok storage meshes."""

import argparse
from collections import Counter
import json
from pathlib import Path
import struct

import numpy as np
from scipy.spatial import cKDTree

from calculate_port import read_graph
from terrain_compile import Container


HAVOK_HEADER = (0x67e0e067, 0x20c0c020, 0, 16, 0x01000104, 0, 0x70c4c47a, 0x50500)
HAVOK_CLASSES = (0x70c4c47a, 0xaf2ea797, 0x2132df59, 0x571b8546, 0x23418529)


def carp(data):
    marker = bytes(data[:128]).find(b"PRAC")
    if marker < 0:
        raise ValueError("UC collision CARP signature")
    found = {}
    limit = len(data)
    for at in range(marker + 16, len(data) - 15, 16):
        if at >= limit:
            break
        tag, packed, count, relative = struct.unpack_from("<4I", data, at)
        if tag == 0xaaaaaaaa:
            break
        name = bytes(data[at + 2:at + 4])[::-1]
        if name not in (b"ci", b"hk"):
            continue
        start, size = at + relative, packed >> 8
        if packed & 255 != 3 or not at + 16 <= start < start + size <= len(data):
            raise ValueError(f"UC collision article extent at {at:#x}: {name!r}")
        limit = min(limit, start)
        identity = name, tag & 65535
        if identity in found:
            raise ValueError("Duplicate UC collision article")
        found[identity] = data[start:start + size], count
    return found


def havok_mesh(data):
    *header, base, local, global_, virtual = struct.unpack_from("<12I", data)
    if (tuple(header) != HAVOK_HEADER or base != 48 or not base + local <= virtual <= len(data)
            or not local <= global_ <= virtual or (virtual - base - local) % 8
            or (len(data) - virtual) % 8):
        raise ValueError("Unknown UC Havok pack layout")
    limit = local
    virtual_entries = [row for row in struct.iter_unpack("<2I", data[virtual:])
                       if row != (0xffffffff, 0xffffffff)]
    if tuple(kind for _, kind in virtual_entries) != HAVOK_CLASSES:
        raise ValueError("Unknown UC Havok class signatures")
    storage, _ = virtual_entries[-1]
    ref = {}
    for source, destination in struct.iter_unpack("<2I", data[base + local:virtual]):
        if (source, destination) == (0xffffffff, 0xffffffff):
            continue
        if source in ref or not (source + 4 <= limit and destination < limit):
            raise ValueError("Invalid UC Havok local relocation")
        ref[source] = destination

    def read_array(field, stride, dtype, owner=storage):
        location = owner + field
        size, capacity = struct.unpack_from("<II", data, base + location + 4)
        target = ref[location]
        if not size or size > (capacity & 0x3fffffff) or target + size * stride > limit:
            raise ValueError("UC Havok array range")
        return np.frombuffer(data, dtype, size, base + target)

    vertices = read_array(8, 16, np.dtype(("<f4", 4)))[:, :3]
    indices = read_array(20, 2, "<u2").reshape(-1, 4)
    material_slots = read_array(44, 1, "u1")
    material_codes = read_array(56, 4, "<u4")
    if (not np.isfinite(vertices).all() or indices[:, :3].max() >= len(vertices)
            or len(material_slots) != len(indices) or material_slots.max() >= len(material_codes)):
        raise ValueError("UC Havok triangle bounds")
    source_surfaces = read_array(8, 4, "<u4", virtual_entries[0][0])
    face_codes = material_codes[material_slots]
    surface_slots = (face_codes >> 19) & 31
    if surface_slots.max() >= len(source_surfaces):
        raise ValueError("UC simsurface table index out of range")
    return vertices[indices[:, :3]], material_slots.copy(), face_codes, source_surfaces[surface_slots]


def recover(source, translate, *, include_surface_hashes=False):
    bank = Container(source, "systems")
    triangles = []
    materials = []
    codes = []
    hashes = []
    sections = []
    groups = []
    stats = Counter()
    unknown = []
    articles = data = meshes = None
    try:
        for key, meta in bank.entries.items():
            origin = meta["metadata"]["origin"]
            if origin["chunk"] != "0003b801":
                continue
            stats["sourcePacks"] += 1
            payload = bank.get(key)
            try:
                articles = carp(payload)
                meshes = {number: havok_mesh(data) for (kind, number), (data, _) in articles.items()
                          if kind == b"hk"}
                for (kind, _), (data, count) in articles.items():
                    if kind != b"ci":
                        continue
                    if len(data) != 68 * count:
                        raise ValueError("UC collision instance stride")
                    for offset in range(0, len(data), 68):
                        first = np.array(struct.unpack_from("<3f", data, offset))
                        third = np.array(struct.unpack_from("<3f", data, offset + 36))
                        position = np.array(struct.unpack_from("<3f", data, offset + 52))
                        basis = np.array([first, np.cross(third, first), third])
                        group, reference = struct.unpack_from("<HH", data, offset + 24)
                        if not np.isfinite(position).all() or np.max(np.abs(basis @ basis.T - np.eye(3))) > .02:
                            raise ValueError("UC collision instance transform basis")
                        shape, slots, material_codes, surface_hashes = meshes[reference]
                        world = ((shape - position) @ basis)[:, :, [2, 0, 1]] * [1, -1, 1] + translate
                        triangles.append(np.asarray(world, "<f4"))
                        materials.append(slots)
                        codes.append(material_codes)
                        hashes.append(surface_hashes)
                        sections.append(np.full(len(shape), origin["streamSection"], "<u2"))
                        groups.append(np.full(len(shape), group, "<u2"))
                        stats["instances"] += 1
                stats["shapeArticles"] += len(meshes)
                stats["decodedPacks"] += 1
            except (ValueError, KeyError, struct.error) as exc:
                unknown.append(dict(origin=origin, error=str(exc)))
            del payload
    finally:
        # Views used for transient CARP article reads are released on function exit.
        del articles, data, meshes
        bank.close()
    result = (np.concatenate(triangles), np.concatenate(materials), np.concatenate(codes),
            np.concatenate(sections), np.concatenate(groups), stats, unknown)
    return result + (np.concatenate(hashes),) if include_surface_hashes else result


def floor_audit(points, triangles):
    low, high = triangles.min(axis=1), triangles.max(axis=1)
    normal = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
    ground = np.abs(normal[:, 2]) >= np.maximum(1e-6, np.linalg.norm(normal, axis=1) * .05)
    triangles, normal, low, high = triangles[ground], normal[ground], low[ground], high[ground]
    center = (low + high) / 2
    radius = np.linalg.norm(high[:, :2] - center[:, :2], axis=1)
    # Large triangles are rare and are queried separately to keep local lookup bounded.
    regular = radius <= 64
    tree = cKDTree(center[regular, :2])
    regular_ids, large_ids = np.flatnonzero(regular), np.flatnonzero(~regular)
    misses = []
    offsets = []
    for index, point in enumerate(points):
        candidate = np.concatenate((regular_ids[tree.query_ball_point(point[:2], 64)], large_ids))
        matching = candidate[(low[candidate, :2] <= point[:2]).all(axis=1) &
                             (high[candidate, :2] >= point[:2]).all(axis=1)]
        t = triangles[matching]
        p = point[:2]
        inside = np.empty((len(t), 3))
        for i in range(3):
            edge = t[:, (i + 1) % 3, :2] - t[:, i, :2]
            delta = p - t[:, i, :2]
            inside[:, i] = edge[:, 0] * delta[:, 1] - edge[:, 1] * delta[:, 0]
        mask = (inside >= -1e-5).all(1) | (inside <= 1e-5).all(1)
        n = normal[matching[mask]]
        ref = t[mask, 0]
        difference = ref[:, 2] - ((p - ref[:, :2]) * n[:, :2]).sum(1) / n[:, 2] - point[2]
        nearest = float(difference[np.argmin(abs(difference))]) if len(difference) else None
        if nearest is None or abs(nearest) > 3:
            misses.append([index, nearest])
        else:
            offsets.append(nearest)
    return dict(nodes=len(points), withinThreeMetres=len(offsets), misses=misses)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("source", "master", "manifest", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    placement = json.loads(args.manifest.read_bytes())
    transform = placement.get("transform", placement)["translation"]
    points, slots, codes, sections, groups, counts, unknown, hashes = recover(args.source, transform, include_surface_hashes=True)
    if unknown:
        raise ValueError(f"Unsupported collision packs: {unknown[:3]}")
    nodes, _, _ = read_graph(args.master.read_bytes())
    roads = nodes[:, [2, 0, 1]] * [1, -1, 1] + transform
    report = dict(statistics=dict(counts), triangles=len(points), unsupportedPacks=unknown,
                  materialSlots={int(key): int(value) for key, value in zip(*np.unique(slots, return_counts=True))},
                  materialCodes={f"{key:08x}": int(value) for key, value in zip(*np.unique(codes, return_counts=True))},
                  floorAudit=floor_audit(roads, points), sourceSurfaceHashes={f"{k:08x}": int(v) for k, v in zip(*np.unique(hashes, return_counts=True))})
    args.output.mkdir(parents=True, exist_ok=False)
    np.savez_compressed(args.output / "tcb-collision-ir.npz", triangles=points, materialSlots=slots,
                        materialCodes=codes, surfaceHashes=hashes, streamSections=sections, groups=groups)
    (args.output / "collision-report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(dict(counts, triangles=len(points), unknown=len(unknown),
                          roadFloorHits=report["floorAudit"]["withinThreeMetres"])))
