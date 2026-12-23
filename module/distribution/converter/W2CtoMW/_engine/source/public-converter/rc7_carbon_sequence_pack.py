"""Package converted Carbon sequences and rebuild track placements from local W2C."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys


PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT / "compiler/source-runtime"))
from audit_breaker_sequences import chunks, sequences


BANKS = ("sequences", "cameras", "sequence-routes")
MAX_RESOURCE = 4 * 1024**2
SCENE_NAME = re.compile(r"[A-Za-z0-9_]{1,96}")


def canonical(data):
    return json.dumps(data, sort_keys=True, separators=(",", ":")).encode("utf-8")


def fingerprint(data):
    return hashlib.sha256(data).hexdigest()


def bounded(path):
    with path.open("rb") as stream:
        data = stream.read(MAX_RESOURCE + 1)
    if not 0 < len(data) <= MAX_RESOURCE:
        raise ValueError(f"Invalid Carbon resource size: {path.name}")
    return data


def game_hash(name):
    result = 0xffffffff
    for value in name.encode("ascii"):
        result = (result * 33 + value) & 0xffffffff
    return result


def marker_routes(scene_plan):
    if not isinstance(scene_plan, list) or not 0 < len(scene_plan) <= 512:
        raise ValueError("Invalid Carbon camera route count")
    names = set()
    result = []
    for row in scene_plan:
        scene, marker = row["target"], row["marker"]
        if (not SCENE_NAME.fullmatch(scene) or not SCENE_NAME.fullmatch(marker)
                or not scene.startswith("w2v2_cam_") or scene in names
                or type(row["unplaced"]) is not bool):
            raise ValueError("Invalid or duplicate Carbon camera route")
        result.append({"target": scene, "marker": marker, "unplaced": row["unplaced"]})
        names.add(scene)
    return result


def local_markers(master, routes):
    payloads = [data for kind, _, data in chunks(master) if kind == 0x34146]
    if len(payloads) != 1 or payloads[0][:8] != b"\x11" * 8 or (len(payloads[0]) - 8) % 48:
        raise ValueError("Unexpected W2C camera marker bank")
    originals = {}
    for position in range(8, len(payloads[0]), 48):
        row = payloads[0][position:position + 48]
        key, = struct.unpack_from("<I", row, 8)
        originals.setdefault(key, []).append(row)
    body = bytearray()
    for route in marker_routes(routes):
        marker = originals.get(game_hash(route["marker"]), ())
        if not marker and not route["unplaced"]:
            raise ValueError(f"W2C marker is missing: {route['marker']}")
        target = game_hash(route["target"])
        for original in marker:
            record = bytearray(original)
            record[:8] = bytes(8)
            x, y, z = struct.unpack_from("<3f", record, 16)
            struct.pack_into("<3f", record, 16, x - 6016, y + 546, z)
            body.extend(struct.pack("<I", target) + record)
    return struct.pack("<4I", 0x314D4243, 1, len(body) // 52, 52) + body


def verify_banks(compiled, routes):
    route_data = json.loads(compiled["sequence-routes"])
    if (route_data["schema"] != 1
            or {row["target"] for row in route_data["engines"]} != set(sequences(compiled["sequences"]))):
        raise ValueError("Carbon pursuit sequence closure differs")
    expected_scenes = {route["target"] for route in routes}
    if {row["name"] for row in route_data["cameraScenes"]} != expected_scenes:
        raise ValueError("Carbon pursuit camera route names differ")
    containers = list(chunks(compiled["cameras"]))
    if len(containers) != 1 or containers[0][0] != 0x8003B200:
        raise ValueError("Carbon pursuit camera bank shape differs")
    camera_ids = set()
    for kind, _, body in chunks(containers[0][2]):
        if kind != 0x3B210 or len(body) < 8:
            raise ValueError("Carbon pursuit camera group is invalid")
        key, count = struct.unpack_from("<II", body)
        if key in camera_ids or count != 1:
            raise ValueError("Carbon pursuit camera group identity differs")
        camera_ids.add(key)
    if camera_ids != {game_hash(name) for name in expected_scenes}:
        raise ValueError("Carbon pursuit camera bank closure differs")


def make_pack(work, destination, w2c_master):
    """Build from the exact output of the pinned developer Carbon conversion."""
    compiled = {key: bounded(work / key) for key in BANKS}
    routes = marker_routes(json.loads(bounded(work / "camera-source/camera-plan.json")))
    verify_banks(compiled, routes)
    if local_markers(w2c_master.read_bytes(), routes) != bounded(work / "camera-markers"):
        raise ValueError("Local camera placement regeneration differs from the Carbon conversion")
    manifest = {"schema": 1, "owner": "Carbon", "resources": {
        key: {"bytes": len(value), "sha256": fingerprint(value)} for key, value in compiled.items()},
        "markerRoutes": routes}
    destination.mkdir()
    for key, value in compiled.items():
        (destination / key).write_bytes(value)
    (destination / "manifest.json").write_bytes(canonical(manifest))
    return manifest


def load_pack(source, w2c_master):
    manifest = json.loads(bounded(source / "manifest.json"))
    if (manifest["schema"] != 1 or manifest["owner"] != "Carbon"
            or set(manifest["resources"]) != set(BANKS)):
        raise ValueError("Unrecognized converted Carbon pursuit pack")
    routes = marker_routes(manifest["markerRoutes"])
    compiled = {}
    for key, expected in manifest["resources"].items():
        data = bounded(source / key)
        if len(data) != expected["bytes"] or fingerprint(data) != expected["sha256"]:
            raise ValueError(f"Converted Carbon resource differs: {key}")
        compiled[key] = data
    verify_banks(compiled, routes)
    compiled["camera-markers"] = local_markers(w2c_master.read_bytes(), routes)
    return compiled


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("make", "verify"))
    parser.add_argument("source", type=Path)
    parser.add_argument("master", type=Path)
    parser.add_argument("output", type=Path, nargs="?")
    args = parser.parse_args()
    if args.action == "make":
        if args.output is None:
            parser.error("make requires a new output directory")
        result = make_pack(args.source, args.output, args.master)
    else:
        result = {key: fingerprint(data) for key, data in load_pack(args.source, args.master).items()}
    print(json.dumps(result, ensure_ascii=False))


if __name__ == "__main__":
    main()
