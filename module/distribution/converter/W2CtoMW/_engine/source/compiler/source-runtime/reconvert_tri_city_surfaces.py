"""Recompile the detached UC city's physical surfaces, then rebase its installed connector."""
import argparse
import hashlib
import json
import os
import tempfile
from pathlib import Path
import struct

import numpy as np

from tri_city_collision import recover
from tri_city_connection import FACE, collision_faces, write_wmc
from tri_city_surface_map import NATIVE_NAMES


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def save(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")


def verify(path, expected):
    if digest(path) != expected:
        raise ValueError(f"Fingerprint mismatch: {path}")


class Bank:
    def __init__(self, path):
        data = path.read_bytes()
        magic, version, count, nodes, size = struct.unpack_from("<5I", data)
        if (magic, version) != (0x31434d57, 1) or not count or not nodes or not 0 < size <= 65536:
            raise ValueError(f"Invalid collision header: {path}")
        start = 20 + 80 * size
        offset = start + 32 * nodes
        if offset + count * FACE.itemsize != len(data):
            raise ValueError(f"Invalid collision bank extent: {path}")
        self.names = [data[i:i+80].split(b"\0")[0].decode("ascii") for i in range(20, start, 80)]
        self.nodes = data[start:offset]
        self.faces = np.frombuffer(data, FACE, count, offset)
        if len(set(self.names)) != size or self.faces["surface"].max() >= size:
            raise ValueError(f"Invalid collision material table: {path}")

    def with_surfaces(self, path, names, slots):
        path.parent.mkdir(parents=True, exist_ok=True)
        faces = self.faces.copy()
        faces["surface"] = slots
        with path.open("xb") as stream:
            stream.write(struct.pack("<5I", 0x31434d57, 1, len(faces), len(self.nodes)//32, len(names)))
            for name in names:
                stream.write(name.encode("ascii").ljust(80, b"\0"))
            stream.write(self.nodes)
            stream.write(faces.tobytes())


def geometry_keys(faces):
    # Include orientation and wall/floor behavior. Occurrence within an equal-key
    # run keeps duplicate source triangles distinct during the connector rebase.
    packed = np.empty((len(faces), 10), "<u4")
    packed[:, :9] = faces["points"].reshape(-1, 9).view("<u4")
    packed[:, 9] = faces["wall"]
    return packed.view("V40").ravel()


def correspond(original, edited):
    a, b = geometry_keys(original), geometry_keys(edited)
    left, right = np.argsort(a, kind="stable"), np.argsort(b, kind="stable")
    a, b = a[left], b[right]
    start = np.searchsorted(a, b)
    ordinal = np.arange(len(b)) - np.maximum.accumulate(np.where(
        np.r_[True, b[1:] != b[:-1]], np.arange(len(b)), 0))
    pos = start + ordinal
    match = pos < len(a)
    match[match] = a[pos[match]] == b[match]
    return left[pos[match]], right[match]


def build(source, placement, detached_game, game, out):
    prefix = Path("W2CMWPublic/AddOns/TriCityBay")
    base = detached_game / prefix
    city = game / prefix
    mount = read_json(base / "mount.json")
    active = read_json(city / "mount.json")
    if "connectorSha256" in mount or any(mount[k] != active[k] for k in
            ("buildId", "baseBuildId", "indexSha256", "collisionSha256")):
        raise ValueError("Detached and connected city generations differ")
    verify(base / "World/L5RA.w2i", mount["indexSha256"])
    verify(base / "collision.wmc", mount["collisionSha256"])
    verify(city / "collision.wmc", active["collisionSha256"])
    verify(detached_game / "TRACKS/L2RA.BUN", mount["roadMasterSha256"])
    verify(game / "TRACKS/L2RA.BUN", active["roadMasterSha256"])
    verify(city / "Connector/geometry.json", active["connectorSha256"])
    overlay = read_json(city / "Connector/geometry.json")
    if overlay["baseCollision"] != active["collisionSha256"] or overlay["roadMaster"] != active["roadMasterSha256"]:
        raise ValueError("Connector does not target this city and road network")
    verify(city / "Connector/collision.wmc", overlay["collision"])
    transform = read_json(placement)
    if transform.get("yawDegrees", 0) != 0:
        raise ValueError("Unsupported UC rotation")
    points, _, codes, _, groups, stats, unknown, hashes = recover(source, transform["translation"], include_surface_hashes=True)
    if unknown or stats["decodedPacks"] != stats["sourcePacks"]:
        raise ValueError(f"Unsupported UC packs: {unknown[:3]}")
    empty = np.empty((0, 3, 3), "<f4")
    faces, report = collision_faces(dict(triangles=points, groups=groups,
                                        materialCodes=codes, surfaceHashes=hashes), empty, empty)
    out.mkdir(parents=True, exist_ok=True)
    target = out / "payload" / prefix
    target.mkdir(parents=True, exist_ok=True)
    path = target / "collision.wmc"
    write_wmc(path, faces, NATIVE_NAMES)
    mount["collisionSha256"] = digest(path)
    save(out / "detached/mount.json", mount)
    before, after = Bank(base / "collision.wmc"), Bank(path)
    if before.nodes != after.nodes or not np.array_equal(geometry_keys(before.faces), geometry_keys(after.faces)):
        # A different partition implementation may reorder otherwise identical triangles.
        i, j = correspond(before.faces, after.faces)
        if len(i) != len(before.faces) or len(i) != len(after.faces):
            raise ValueError("Detached city geometry or wall flags differ")
        source_slots = np.empty(len(i), "<u4")
        source_slots[i] = after.faces["surface"][j]
    else:
        source_slots = after.faces["surface"]
    connected = Bank(city / "Connector/collision.wmc")
    names = list(dict.fromkeys([*connected.names, *NATIVE_NAMES]))
    src, dst = correspond(before.faces, connected.faces)
    # Keep explicit overrides (even when their triangle geometry was retained).
    original_slots = np.array([names.index(n) for n in before.names])[before.faces["surface"][src]]
    inherit = original_slots == connected.faces["surface"][dst]
    slots = connected.faces["surface"].copy()
    slots[dst[inherit]] = np.array([names.index(n) for n in after.names])[source_slots[src[inherit]]]
    edited_path = target / "Connector/collision.wmc"
    connected.with_surfaces(edited_path, names, slots)
    checked = Bank(edited_path)
    if checked.nodes != connected.nodes or not np.array_equal(geometry_keys(checked.faces), geometry_keys(connected.faces)):
        raise ValueError("Connector geometry changed on reattachment")
    overlay.update(baseCollision=mount["collisionSha256"], collision=digest(edited_path))
    save(target / "Connector/geometry.json", overlay)
    active.update(collisionSha256=mount["collisionSha256"], connectorSha256=digest(target / "Connector/geometry.json"))
    save(target / "mount.json", active)
    components_path = Path("W2CMWPublic/components.json")
    components = read_json(game / components_path)
    delta = {}
    for file in (path, edited_path, target / "Connector/geometry.json", target / "mount.json"):
        rel = file.relative_to(out / "payload").as_posix()
        old_hash, new_hash = digest(game / rel), digest(file)
        delta[rel] = dict(before=old_hash, after=new_hash)
        if rel in components["files"]:
            if components["files"][rel].lower() != old_hash:
                raise ValueError(f"Stale components inventory: {rel}")
            components["files"][rel] = new_hash
    save(out / "payload" / components_path, components)
    delta[components_path.as_posix()] = dict(before=digest(game / components_path), after=digest(out / "payload" / components_path))
    save(out / "payload-manifest.json", delta)
    report.update(sourcePacks=dict(stats), nativeNames=after.names, connectedFaces=len(slots),
                  inheritedFaces=int(inherit.sum()), explicitOverrides=int((~inherit).sum()),
                  retainedAuthoredFaces=len(slots)-len(src), omittedCityFaces=len(source_slots)-len(src),
                  detachedRoadMaster=mount["roadMasterSha256"], reconnectedRoadMaster=active["roadMasterSha256"])
    save(out / "surface-conversion.json", report)
    print(json.dumps(report))


def run(source, placement, detached_game, game, out):
    if out.exists():
        raise FileExistsError(f"Choose a new output directory: {out}")
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as scratch:
        staged = Path(scratch) / "result"
        build(source, placement, detached_game, game, staged)
        os.rename(staged, out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("source", "placement", "detached_game", "game", "out"):
        parser.add_argument(key, type=Path)
    run(**vars(parser.parse_args()))
