"""Restore the saved Turnpike and Palmont removals in locally generated data."""

from hashlib import sha256
import json
from pathlib import Path
import struct

import numpy as np

from tri_city_connection import FACE, write_wmc


RECIPE = Path(__file__).with_name("rc7-route-repairs.json")


def load_recipe():
    recipe = json.loads(RECIPE.read_bytes())
    if recipe["schema"] != 1:
        raise ValueError("Unsupported RC7 route repair recipe")
    return recipe


def collision_records(raw):
    magic, version, count, nodes, materials = struct.unpack_from("<5I", raw)
    start = 20 + nodes * 32 + materials * 80
    if (magic, version) != (0x31434D57, 1) or len(raw) != start + count * FACE.itemsize:
        raise ValueError("Invalid native collision bank")
    names = [raw[i:i + 80].split(b"\0", 1)[0].decode("ascii") for i in range(20, 20 + 80 * materials, 80)]
    return np.frombuffer(raw, FACE, offset=start), names


def retain_collision(path, faces, names, ordinals):
    keep = np.ones(len(faces), dtype=bool)
    keep[ordinals] = False
    remaining = faces[keep]
    pending = path.with_suffix(".repair.wmc")
    try:
        nodes = write_wmc(pending, remaining, names)
        verified, palette = collision_records(pending.read_bytes())
        if palette != names or not np.array_equal(np.sort(remaining.view("V44")), np.sort(verified.view("V44"))):
            raise ValueError("The saved route repair changed another collision face")
        pending.replace(path)
    finally:
        pending.unlink(missing_ok=True)
    return {"triangles": len(remaining), "nodes": nodes, "collisionSha256": sha256(path.read_bytes()).hexdigest()}


def repair_turnpike(path):
    spec = load_recipe()["rockportTurnpike"]
    raw = path.read_bytes()
    if sha256(raw).hexdigest() != spec["collisionSha256"]:
        raise ValueError("The Turnpike collision differs from the saved editor source")
    faces, names = collision_records(raw)
    indices = spec["floor"] + spec["walls"]
    if (len(indices) != 1903 or len(set(indices)) != 1903 or min(indices) < 0 or max(indices) >= len(faces)
            or np.any(faces["wall"][spec["floor"]] != 0) or np.any(faces["wall"][spec["walls"]] != 1)):
        raise ValueError("The Turnpike collision selections differ from the saved edits")
    return retain_collision(path, faces, names, indices)


def turnpike_prop_edits(catalog):
    expected = set(load_recipe()["rockportTurnpike"]["props"])
    magic, count = struct.unpack_from("<4sI", catalog)
    if magic != b"WMP1" or len(catalog) != 8 + count * 64 or len(expected) != 136:
        raise ValueError("The Turnpike's source prop catalog is invalid")
    removed = []
    matched = set()
    for index in range(count):
        start = 8 + 64 * index
        # The converter can reassign the attribute parameter. The remaining
        # placement record is stable across receiving MW configurations.
        identity = sha256(catalog[start:start + 40] + catalog[start + 44:start + 64]).hexdigest()
        if identity in expected:
            if identity in matched:
                raise ValueError("The saved Turnpike equipment is ambiguous")
            matched.add(identity)
            removed.append(index)
    if matched != expected:
        raise ValueError("The saved Turnpike equipment could not be identified")
    return {"schema": 1, "sourceCatalogSha256": sha256(catalog).hexdigest(), "remove": removed, "place": []}


def repair_united_palmont(path):
    expected = set(load_recipe()["unitedPalmontWalls"])
    faces, names = collision_records(path.read_bytes())
    removed = []
    matched = set()
    for index in np.flatnonzero(faces["wall"] == 1):
        points = faces["points"][index]
        order = np.lexsort((points[:, 2], points[:, 1], points[:, 0]))
        identity = sha256(points[order].tobytes()).hexdigest()
        if identity in expected:
            if identity in matched or names[faces["surface"][index]] != "asphalt_no_leaves":
                raise ValueError("The saved Palmont wall is ambiguous")
            matched.add(identity)
            removed.append(index)
    if len(expected) != 8 or matched != expected:
        raise ValueError("The converted United collision is missing a saved Palmont barrier face")
    return retain_collision(path, faces, names, removed)
