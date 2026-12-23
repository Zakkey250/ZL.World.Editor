"""Rebuild an edited collision layer from native source faces and its saved tree."""

from hashlib import sha256
import struct

import numpy as np

from rc7_route_repairs import FACE, collision_records


ORDINAL = np.dtype("<u4")
NODE = struct.Struct("<6f2I")
LEAF = 1 << 31


def collision_layout(source, order, branches, additions=None):
    """Reconstruct exact bounds from the selected local faces."""
    original, materials = collision_records(source)
    if additions is not None:
        original = np.concatenate((original, additions))
    order = np.asarray(order, dtype=ORDINAL)
    if not len(order) or np.any(order >= len(original)):
        raise ValueError("Saved collision selection exceeds the local source")
    faces = original[order]
    return build_layout(faces, materials, branches)


def build_layout(faces, materials, branches):
    low = faces["points"].min(axis=1)
    high = faces["points"].max(axis=1)
    tree = bytearray(len(branches) * NODE.size)
    visited = set()
    covered = 0

    def bounds(index):
        nonlocal covered
        if not 0 <= index < len(branches) or index in visited:
            raise ValueError("Invalid authored collision tree branch")
        visited.add(index)
        a, b = map(int, branches[index])
        if b & LEAF:
            length = b & ~LEAF
            if not length or a != covered or a + length > len(faces):
                raise ValueError("Invalid authored collision tree leaf")
            minimum = low[a:a + length].min(axis=0)
            maximum = high[a:a + length].max(axis=0)
            covered += length
        else:
            before, after = bounds(a), bounds(b)
            minimum = np.minimum(before[0], after[0])
            maximum = np.maximum(before[1], after[1])
        NODE.pack_into(tree, index * NODE.size, *minimum, *maximum, a, b)
        return minimum, maximum

    bounds(0)
    if len(visited) != len(branches) or covered != len(faces):
        raise ValueError("Incomplete authored collision tree")
    header = struct.pack("<5I", 0x31434D57, 1, len(faces), len(branches), len(materials))
    palette = b"".join(name.encode("ascii").ljust(80, b"\0") for name in materials)
    return header + palette + tree + faces.tobytes()


def checked_replay(source, recipe, additions=None):
    if sha256(source).hexdigest() != recipe["sourceSha256"]:
        raise ValueError("The generated collision layer differs from the saved edit source")
    data = collision_layout(source, recipe["faces"], recipe["tree"], additions)
    if sha256(data).hexdigest() != recipe["targetSha256"]:
        raise ValueError("The rebuilt collision layer differs from the saved editor result")
    return data


def remove_saved_faces(source, recipe):
    """Delete verified edited faces while preserving the original BVH partition."""
    faces, materials = collision_records(source)
    removed = np.asarray(recipe["ordinals"], dtype=ORDINAL)
    if (sha256(source).hexdigest() != recipe["source"] or not len(removed)
            or len(removed) != len(np.unique(removed)) or np.any(removed >= len(faces))
            or sorted(sha256(faces[i].tobytes()).hexdigest() for i in removed) != recipe["faces"]):
        raise ValueError("The United collision faces differ from the RC7fix project")
    keep = np.ones(len(faces), dtype=bool)
    keep[removed] = False
    prefix = np.concatenate(([0], np.cumsum(keep)))
    count, = struct.unpack_from("<I", source, 12)
    nodes = np.ndarray((count, 2), "<u4", source, 20 + 80 * len(materials) + 24, (32, 4))

    # The existing branches keep each leaf contiguous. Compact empty branches
    # without repartitioning or changing the surviving faces.
    def prune(index):
        left, right = map(int, nodes[index])
        if right & LEAF:
            end = left + (right & ~LEAF)
            start = int(prefix[left])
            size = int(prefix[end]) - start
            return (start, size | LEAF) if size else None
        first, second = prune(left), prune(right)
        if first is None or second is None:
            return first if second is None else second
        return first, second

    branches = []

    def number(branch):
        index = len(branches)
        branches.append(None)
        left, right = branch
        branches[index] = branch if isinstance(left, int) else (number(left), number(right))
        return index

    number(prune(0))
    return build_layout(faces[keep], materials, branches)


def moved_faces(source, recipe):
    """Rebuild authored San Juan collision from the selected W2C corners."""
    if sha256(source).hexdigest() != recipe["sourceSha256"]:
        raise ValueError("The local San Juan collision does not match the saved source")
    stock, _ = collision_records(source)
    vertices = stock["points"].reshape(-1, 3)
    faces = np.empty(len(recipe["triangles"]), dtype=FACE)
    for index, row in enumerate(recipe["triangles"]):
        faces[index] = stock[row] if type(row) is int else (vertices[row[:3]], row[3], row[4])
    basis = np.asarray(recipe["basis"], dtype=np.float64)
    translation = np.asarray(recipe["translation"], dtype=np.float64)
    faces["points"] = faces["points"].astype(np.float64) @ basis + translation
    for index, *values in recipe["corrections"]:
        offsets = np.asarray(values).reshape(3, 3)
        if not np.isfinite(offsets).all() or np.max(np.abs(offsets)) >= 30:
            raise ValueError("San Juan correction exceeds the saved local geometry bounds")
        faces[index]["points"] = faces[index]["points"].astype(np.float64) + offsets
    return faces


def anchored_faces(stock, corrections, control_points=()):
    """Apply authored junction edits relative to original collision vertices."""
    vertices = stock["points"].reshape(-1, 3)
    if len(control_points):
        control = np.asarray(control_points, dtype="<f4")
        if control.ndim != 2 or control.shape[1] != 3 or not np.isfinite(control).all():
            raise ValueError("Invalid authored junction control points")
        vertices = np.concatenate((vertices, control))
    faces = np.empty(len(corrections), dtype=FACE)
    for i, (indices, offsets, surface, wall) in enumerate(corrections):
        offsets = np.asarray(offsets).reshape(3, 3)
        if not np.isfinite(offsets).all() or np.max(np.abs(offsets)) >= 30:
            raise ValueError("Saved junction edit exceeds the local collision bounds")
        faces[i] = (vertices[indices].astype(np.float64) + offsets, surface, wall)
    return faces


def connector_collision(city_source, base_source, recipe):
    """Resolve the saved connector vertices against both local collision layers."""
    if (sha256(city_source).hexdigest() != recipe["citySha256"].item()
            or sha256(base_source).hexdigest() != recipe["baseSha256"].item()):
        raise ValueError("The local connector collision sources differ from the saved edits")
    city, _ = collision_records(city_source)
    base, _ = collision_records(base_source)
    vertices = np.concatenate((city["points"].reshape(-1, 3), base["points"].reshape(-1, 3),
                               recipe["controlPoints"]))
    references, residuals = recipe["references"], recipe["residuals"]
    if (references.max() >= len(vertices) or not np.isfinite(residuals).all()
            or np.abs(residuals).max() >= 30):
        raise ValueError("The saved connector exceeds its source vertex bounds")
    relocated = vertices[references].astype(np.float64)
    nonzero = residuals != 0
    relocated[nonzero] += residuals[nonzero]
    for axis in range(3):
        negative_zero = recipe["zeroSigns"][:, axis]
        is_zero = relocated[:, axis] == 0
        relocated[is_zero, axis] = np.copysign(0., np.where(negative_zero[is_zero], -1., 1.))
    corners = recipe["corners"]
    materials = recipe["materials"].tolist()
    surface, wall = recipe["surface"], recipe["wall"]
    if corners.max() >= len(relocated) or surface.max() >= len(materials) or wall.max() > 1:
        raise ValueError("Invalid saved connector triangles")
    faces = np.empty(len(corners), dtype=FACE)
    faces["points"] = relocated[corners]
    faces["surface"], faces["wall"] = surface, wall
    result = build_layout(faces, materials, recipe["tree"])
    if sha256(result).hexdigest() != recipe["targetSha256"].item():
        raise ValueError("The rebuilt connector collision differs from the saved editor result")
    return result


def correct_city_ground_materials(source, recipe):
    """Apply the visually matched road materials to a checked connector bank."""
    if sha256(source).hexdigest() != recipe["inputSha256"]:
        raise ValueError("The Tri-City Bay surface edit does not match the collision source")
    result = bytearray(source)
    faces, materials = collision_records(result)
    rail = materials.index("railroad")
    ground = np.flatnonzero((faces["surface"] == rail) & (faces["wall"] == 0))
    if len(ground) != recipe["railGroundFaces"]:
        raise ValueError("The Tri-City Bay railroad face inventory differs")

    assigned = np.zeros(len(ground), dtype=bool)
    for name, update in recipe["surfaces"].items():
        selected = np.zeros(len(ground), dtype=bool)
        for start, stop in update["ranges"]:
            if not 0 <= start < stop <= len(ground):
                raise ValueError("Tri-City Bay surface edit out of range")
            selected[start:stop] = True
        if selected.sum() != update["faces"] or (selected & assigned).any():
            raise ValueError("Tri-City Bay surface edit count differs")
        assigned |= selected
        faces["surface"][ground[selected]] = materials.index(name)
    return result
