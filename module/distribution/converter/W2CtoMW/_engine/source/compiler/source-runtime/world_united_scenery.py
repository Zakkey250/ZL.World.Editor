"""Resolve static United placements against a local W2C model inventory."""

from collections import Counter
import struct

import numpy as np

from master import unique
from source_ir import chunks
from world_united_roads import REGIONS, WORLD_TO_MW


RENDER_OFFSET = WORLD_TO_MW[[2, 0, 1]] * [1, -1, 1]


def sections(data):
    for tag, _, start, end in chunks(data):
        if tag != 0x80034100:
            continue
        parts = {}
        for kind, _, offset, stop in chunks(data, start, end):
            if kind in (0x34101, 0x34102, 0x34103):
                if kind in parts:
                    raise ValueError(f"Duplicate scenery chunk {kind:08x}")
                parts[kind] = offset, stop
        at, stop = parts[0x34101]
        if stop - at < 16:
            raise ValueError("Truncated scenery section header")
        section, = struct.unpack_from("<I", data, at + 12)
        at, stop = parts[0x34102]
        infos = memoryview(data)[at:stop]
        at, stop = parts[0x34103]
        while at + 4 <= stop and data[at:at + 4] == b"\x11" * 4:
            at += 4
        instances = memoryview(data)[at:stop]
        if len(infos) % 72 or len(instances) % 96:
            raise ValueError(f"Invalid scenery record size for section {section}")
        yield section, infos, instances


def group_overrides(data):
    """World stores its group indices as 16-bit references to scenery rows."""
    record = unique(data, 0x34109)
    reference = unique(data, 0x34108)
    if len(reference) % 6:
        raise ValueError("Invalid World United group references")
    refs = list(struct.iter_unpack("<3H", reference))
    at = 0
    groups = {}
    while at < len(record):
        group, count = struct.unpack_from("<HH", record, at + 12)
        end = at + 20 + count * 2
        if end > len(record) or group in groups:
            raise ValueError("Invalid World United scenery group")
        indices = struct.unpack_from(f"<{count}H", record, at + 20)
        if any(index >= len(refs) for index in indices):
            raise ValueError("Invalid World United scenery group index")
        groups[group] = tuple(refs[index] for index in indices)
        at = end + 4 - (end & 3)
    if at != len(record):
        raise ValueError("Invalid World United scenery group padding")
    return groups


def matching_sections(data):
    """Select each region intersected by any static placement's source bounds."""
    for section, infos, instances in sections(data):
        found = {r for r in REGIONS if next(placements(infos, instances, r), None) is not None}
        for region in sorted(found):
            yield region, section


def instance_name(infos, instances, ordinal):
    at = ordinal * 96
    if at + 96 > len(instances):
        raise ValueError("Invalid World United group placement")
    info, = struct.unpack_from("<h", instances, at + 84)
    if not 0 <= info < len(infos) // 72:
        raise ValueError("Invalid World United group model")
    return bytes(infos[info*72:info*72+24]).split(b"\0", 1)[0].decode("ascii")


def placements(infos, instances, region=None):
    bounds = REGIONS[region] if region else None
    for at in range(0, len(instances), 96):
        raw = instances[at:at + 96]
        flags, = struct.unpack_from("<I", raw, 12)
        if flags & 0x4000003A:
            continue
        ordinal, = struct.unpack_from("<h", raw, 84)
        if not 0 <= ordinal < len(infos) // 72:
            raise ValueError("Scenery placement has an invalid model index")
        info = infos[ordinal * 72:(ordinal + 1) * 72]
        name = bytes(info[:24]).split(b"\0", 1)[0].decode("ascii")
        if name.startswith(("RFL_", "SHD_", "SHADOW")):
            continue
        if region and name.startswith(("CONNECTOR_PAN_", "CONNECTOR_ROCKPORTOCEAN")):
            continue
        lods = tuple(f"{key:08x}" for key in struct.unpack_from("<4I", info, 24) if key)
        coordinates = np.frombuffer(raw[32:44], "<f4") + RENDER_OFFSET
        if not np.isfinite(coordinates).all():
            raise ValueError("Scenery placement has nonfinite coordinates")
        low = np.frombuffer(raw[:12], "<f4") + RENDER_OFFSET
        high = np.frombuffer(raw[16:28], "<f4") + RENDER_OFFSET
        # Static terrain often has its pivot at the origin. Use its original
        # world-space extent, including the height-independent boundary.
        low_xy = np.minimum(low[:2] * [1, -1], high[:2] * [1, -1])
        high_xy = np.maximum(low[:2] * [1, -1], high[:2] * [1, -1])
        origin = coordinates[:2] * [1, -1]
        if not bounds or ((high_xy >= bounds[:2]) & (low_xy <= bounds[2:])).all() or (
                (origin >= bounds[:2]) & (origin <= bounds[2:])).all():
            yield name, lods, bytes(raw[32:80]), (np.minimum(low, high), np.maximum(low, high))


def placement_bounds_ok(transform, extent, model_bounds):
    position = np.frombuffer(transform[:12], "<f4") + RENDER_OFFSET
    basis = np.frombuffer(transform[12:], "<f4").reshape(3, 3)
    lo, hi = np.asarray(model_bounds).reshape(2, 3)
    center = (lo + hi) / 2 @ basis + position
    radius = (hi - lo) / 2 @ abs(basis)
    return ((center + radius + 2 >= extent[0]) & (center - radius - 2 <= extent[1])).all()


def resolve(rows, base_identities, available, emitted, model_bounds=None):
    """Prefer the first available source LOD, checking every LOD for duplicates."""
    result = []
    missing = Counter()
    count = Counter()
    for name, lods, transform, extent in rows:
        identities = [(key, transform) for key in lods]
        if any(identity in base_identities for identity in identities):
            count["existingW2C"] += 1
            continue
        selected = next((key for key in lods if key in available and
                         (model_bounds is None or placement_bounds_ok(transform, extent, model_bounds[key]))), None)
        if selected is None:
            missing[name, lods] += 1
            continue
        if any(identity in emitted for identity in identities):
            count["duplicateUnited"] += 1
            continue
        emitted.update(identities)
        count["newStatic"] += 1
        count["sourceLodFallback"] += selected != lods[0]
        result.append((selected, transform))
    return result, missing, count


def bake(gpu, resolved, available_materials):
    """Convert resolved placements to the existing terrain writer's input."""
    pieces = []
    missing = Counter()
    for key, transform in resolved:
        _, geometry = gpu.get(key)
        position = np.frombuffer(transform[:12], "<f4") + RENDER_OFFSET
        basis = np.frombuffer(transform[12:], "<f4").reshape(3, 3).astype("f8")
        det = np.linalg.det(basis)
        if not np.isfinite(det) or abs(det) < 1e-12:
            raise ValueError("Scenery placement has a singular basis")
        normal_basis = np.linalg.inv(basis).T
        for material, vertices, indices in geometry:
            texture = material[4]
            if texture not in available_materials:
                missing[texture] += len(indices) // 3
                continue
            output = vertices.copy()
            output[:, :3] = (vertices[:, :3].view("<f4") @ basis + position).astype("<f4").view("<u4")
            normal = vertices[:, 3:6].view("<f4") @ normal_basis
            length = np.linalg.norm(normal, axis=1)
            valid = length > 1e-12
            normal[valid] /= length[valid, None]
            normal[~valid] = (0, 0, 1)
            output[:, 3:6] = normal.astype("<f4").view("<u4")
            if det < 0:
                indices = indices.reshape(-1, 3)[:, [0, 2, 1]].ravel()
            pieces.append((texture, output, indices.astype("<u4")))
    return pieces, missing
