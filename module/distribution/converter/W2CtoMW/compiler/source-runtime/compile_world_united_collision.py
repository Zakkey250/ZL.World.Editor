"""Build region-scoped collision from an exact owner-provided United bank."""

import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct

import numpy as np

from bundle import Reader
from tri_city_connection import FACE, write_wmc
from world_united_collision import UNITED_COLLISION_SHA, parse_bank
from world_united_roads import REGIONS, UNITED_WORLD_SHA, fingerprint


ALIASES = {
    "asphalt_drift": "asphalt", "drift_scoring_band": "asphalt_no_leaves",
    "asphalt_stripe_yellow": "asphalt", "grass_medium_tile": "grass",
    "gravel_drift": "gravel", "tree_canopy": "wood", "puddle": "asphalt",
    "None": "asphalt_no_leaves", "grass_nascar_big": "grass", "grass_nascar_apron": "grass",
}


def surfaces(path):
    if isinstance(path, dict):
        return {int(key, 16): value for key, value in path.items()}
    rows = json.loads(path.read_bytes())["rows"]
    return {int(row["hash"], 16): row["name"] for row in rows if row["class"] == "simsurface"}


def keys(triangles):
    """Compare positions at the original collision geometry's 1/128 m scale."""
    quantized = np.round(triangles * 128).astype("<i4")
    order = np.lexsort((quantized[:, :, 2], quantized[:, :, 1], quantized[:, :, 0]), axis=1)
    data = np.take_along_axis(quantized, order[:, :, None], axis=1)
    return data.reshape(-1, 9).view("V36").ravel()


def base_collision(world):
    reader = Reader(world)
    try:
        bank = reader.read(60, "collision")
    finally:
        reader.close()
    magic, version, count, nodes, materials = struct.unpack_from("<5I", bank)
    at = 20 + nodes * 32 + materials * 80
    if magic != 0x31434d57 or version != 1 or len(bank) != at + count * FACE.itemsize:
        raise ValueError("Invalid W2C collision bank")
    return np.frombuffer(bank, FACE, offset=at)


def compile_addon(united, base_world, mw_attributes, carbon_attributes, destination, inactive_groups=None):
    original = united.read_bytes()
    fingerprint(original, UNITED_COLLISION_SHA)
    excluded = ()
    if inactive_groups is not None:
        group_table = json.loads(inactive_groups.read_bytes())
        if group_table["masterSha256"] != UNITED_WORLD_SHA:
            raise ValueError("Hidden player barrier group source fingerprint")
        excluded = group_table["hiddenPlayerBarrierGroups"]
    if any(type(key) is not int or not 0 < key < 4096 for key in excluded):
        raise ValueError("Invalid hidden player barrier group")
    regions, packs = parse_bank(original, include_surfaces=True, inactive_wall_groups=frozenset(excluded))
    if not regions or packs.get("decoded packs", 0) == 0:
        raise ValueError("Empty United collision")
    mw = surfaces(mw_attributes)
    carbon = surfaces(carbon_attributes)
    carbon.update({0x09ebff97: "grass_medium_tile", 0xc0625782: "asphalt_stripe_yellow",
                   0x40afea0b: "None", 0: "None"})
    # United GLOBAL/attributes.bin 1029ff7469d892c9… names both surfaces
    # and declares grass as their parent. MW has the parent simsurface.
    carbon.update({0x5f7be18b: "grass_nascar_big", 0x586eecf8: "grass_nascar_apron"})
    names = sorted(set(mw.values()))
    indices = {s: i for i, s in enumerate(names)}
    existing = base_collision(base_world)
    lo = existing["points"][:, :, [2, 0]].min(axis=1)
    hi = existing["points"][:, :, [2, 0]].max(axis=1)
    output = {}
    report = {}
    unknown_floor = Counter()
    for region, b in REGIONS.items():
        report[region] = {}
        overlaps = ((hi >= b[:2]) & (lo <= b[2:])).all(axis=1)
        for part in ("floor", "walls"):
            walls = part == "walls"
            tri, hashes = regions[region, part]
            status = {"source": len(tri)}
            normals = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
            valid = (np.linalg.norm(normals, axis=1) >= 1e-7) & np.isfinite(tri).all(axis=(1, 2))
            tri, hashes = tri[valid], hashes[valid]
            matching = existing[overlaps & (existing["wall"] == walls)]["points"]
            signature = keys(tri)
            keep = ~np.isin(signature, keys(matching))
            status["matchingBaseTriangles"] = int((~keep).sum())
            tri, hashes, signature = tri[keep], hashes[keep], signature[keep]
            _, unique = np.unique(signature, return_index=True)
            status["duplicateUnitedTriangles"] = len(tri) - len(unique)
            tri, hashes = tri[unique], hashes[unique]
            records = np.empty(len(tri), FACE)
            records["wall"] = walls
            records["points"] = tri
            for h in np.unique(hashes):
                source_name = carbon.get(int(h), mw.get(int(h)))
                name = ALIASES.get(source_name, source_name)
                mask = hashes == h
                if name not in indices:
                    if not walls:
                        unknown_floor[f"{h:08x}"] += int(mask.sum())
                    name = "concrete" if walls else "asphalt"
                records["surface"][mask] = indices[name]
            status["outputTriangles"] = len(records)
            report[region][part] = status
            output[region, part] = records
    if unknown_floor:
        raise ValueError(f"Unknown native floor surface hashes: {dict(unknown_floor)}")
    faces = np.concatenate(list(output.values()))
    used = sorted(set(faces["surface"]))
    remap = np.zeros(len(names), "<u4")
    remap[used] = np.arange(len(used))
    faces["surface"] = remap[faces["surface"]]
    nodes = write_wmc(destination, faces, [names[k] for k in used])
    return {"collisionSha256": sha256(destination.read_bytes()).hexdigest(), "regions": report,
            "sourcePacks": packs, "hiddenPlayerBarrierGroups": list(excluded), "triangles": len(faces), "nodes": nodes}


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("united", "base_world", "mw_attributes", "carbon_attributes", "destination"):
        cli.add_argument(key, type=Path)
    cli.add_argument("--inactive-groups", type=Path)
    args = cli.parse_args()
    report = compile_addon(**vars(args))
    with args.destination.with_suffix(".json").open("x", encoding="utf-8") as out:
        json.dump(report, out, indent=2)
    print(json.dumps(dict(report, hiddenPlayerBarrierGroups=len(report["hiddenPlayerBarrierGroups"]))))


if __name__ == "__main__":
    main()
