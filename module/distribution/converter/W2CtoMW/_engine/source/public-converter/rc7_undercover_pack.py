"""Connect converted Undercover assets to the user's locally built W2C world."""

import argparse
from contextlib import closing
from hashlib import sha256, file_digest
import json
from pathlib import Path
import shutil
import struct
import sys
from tempfile import TemporaryDirectory

PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT / "compiler/source-runtime"))

from bundle import Reader, canonical
from rc7_originals import profile
from rebind_component_world import check_city_namespace
from tri_city_connection import run as connect_world
from tri_city_map import main as compile_map
from tri_city_roads import insert_converted, read_road_pack


WORLD_FILES = {"L5RA.w2i", "L5RA.w2m", "STREAML5RA.w2d", "L5RA.symbols.json"}
FILES = {
    *(f"World/{name}" for name in WORLD_FILES), "appearance.bin", "mount.json",
    "collision.npz", "placement.json", "roads/roads.json",
    *(f"roads/{name}.data" for name in ("RNnd", "RNsg", "RNpf", "RNrd", "positions", "paths")),
    "map/atlas.json", "map/MINI_MAP_MW2_CHOP.png", "map/WORLDMAPDISTRICTVIEW_CHOP.png",
}
PROP_BINDINGS = "prop-bindings.bin"
PROP_ROW = struct.Struct("<32s28s")


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def read(path):
    return json.loads(path.read_bytes())


def check_city_origin(city, mount):
    symbols = read(city.root / "L5RA.symbols.json")
    supported = {key: row["sha256"] for key, row in profile("undercover")["files"].items()}
    if (symbols["sourceManifest"]["files"] != supported or city.build.hex() != mount["buildId"]
            or sha256(city.index).hexdigest() != mount["indexSha256"]):
        raise ValueError("The Undercover geometry original or index differs")
    definition = read_definition(city)
    if (definition["runtime"] != "TriCityBay" or definition["world"] != "L8R_MW2"
            or "bridgeConnector" in definition or "embeddedBridge" in definition
            or definition["yawDegrees"] == 0):
        raise ValueError("Expected transformed Undercover geometry before local docking")
    props = city.read(61, "native/uc-prop-placements")
    if props != struct.pack("<II",0x50554354,0):
        raise ValueError("The Undercover pack refers to local W2C prop templates")


def read_definition(city):
    return json.loads(city.read(1, "world-definition"))


def make_pack(source, destination):
    geometry = source / "geometry"
    mount = read(geometry / "mount.json")
    with closing(Reader(geometry / "World")) as city:
        check_city_origin(city, mount)
        for identity in city.assets:
            city.read_id(identity)
    inputs = {
        **{f"World/{name}": geometry / "World" / name for name in WORLD_FILES},
        "appearance.bin": geometry / "appearance.bin", "mount.json": geometry / "mount.json",
        "collision.npz": source / "collision-recovered.npz", "placement.json": source / "link-placement.json",
        **{name: source / ("uc-roads-preconverted" if name.startswith("roads/") else "uc-map-preconverted")
                     / Path(name).name for name in FILES if name.startswith(("roads/","map/"))},
    }
    if inputs.keys() != FILES or destination.exists():
        raise ValueError("Choose a new Undercover pack location")
    available = shutil.disk_usage(destination.parent).free
    if available < 50 * 1024**3 + sum(path.stat().st_size for path in inputs.values()) + 128 * 1024**2:
        raise ValueError("Undercover pack would breach the 50 GiB reserve")
    with TemporaryDirectory(dir=destination.parent, prefix=".rc7-undercover-") as temp:
        pending = Path(temp) / "Undercover"
        pending.mkdir()
        files = {}
        for name, path in sorted(inputs.items()):
            target = pending / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)
            original = digest(path)
            if digest(target) != original:
                raise ValueError(f"Converted Undercover copy differs: {name}")
            files[name] = {"bytes": target.stat().st_size, "sha256": original}
        (pending / "component.json").write_bytes(canonical({"schema":1,"owner":"Undercover","files":files}))
        pending.rename(destination)
    return {"files": len(files), "bytes":sum(item["bytes"] for item in files.values())}


def check_pack(root):
    root = root.resolve(strict=True)
    manifest = read(root / "component.json")
    expected = FILES | ({PROP_BINDINGS} if manifest["schema"] == 2 else set())
    if (manifest["schema"] not in (1, 2) or manifest["owner"] != "Undercover"
            or manifest["files"].keys() != expected
            or {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()} != expected | {"component.json"}):
        raise ValueError("Unexpected converted Undercover inventory")
    for name, item in manifest["files"].items():
        path = root / name
        if (path.resolve(strict=True) != path or path.is_symlink() or path.is_junction()
                or not 0 < path.stat().st_size == item["bytes"] <= 3 * 1024**3
                or digest(path) != item["sha256"]):
            raise ValueError(f"Converted Undercover asset fingerprint differs: {name}")
    return root


def bind_props(catalog, bindings):
    magic, count = struct.unpack_from("<4sI", catalog)
    version, rows = struct.unpack_from("<8sI", bindings)
    if (magic != b"WMP1" or len(catalog) != 8 + count * 64 or version != b"TCPROP01"
            or not 0 < rows <= 50000 or len(bindings) != 12 + PROP_ROW.size * rows):
        raise ValueError("Invalid converted Undercover prop catalog")
    source = list(PROP_ROW.iter_unpack(memoryview(bindings)[12:]))
    required = {selector for selector, _ in source}
    matched = {}
    for ordinal in range(count):
        start = 8 + 64 * ordinal
        identity = sha256(catalog[start:start + 40] + catalog[start + 44:start + 64]).digest()
        if identity in required:
            if identity in matched:
                raise ValueError("A converted Undercover prop matches multiple local templates")
            matched[identity] = ordinal
    if matched.keys() != required:
        raise ValueError("The local W2C resources lack a converted Undercover prop template")
    return struct.pack("<4sI", b"TCUP", rows) + b"".join(
        struct.pack("<I", matched[selector]) + pose for selector, pose in source)


def dock_city(component, package, output):
    base_world = package / "World"
    base_master = package / "Core/TRACKS/L2RA.BUN"
    if output.exists() or not output.parent.is_dir():
        raise ValueError("Choose a new city output directory")
    component = check_pack(component)
    placement_path = component / "placement.json"
    placement = read(placement_path)
    original_mount = read(component / "mount.json")
    with closing(Reader(component / "World")) as city, closing(Reader(base_world)) as base:
        check_city_origin(city, original_mount)
        check_city_namespace(city, base)
        if read_definition(city)["translation"] != placement["translation"]:
            raise ValueError("Converted roads and city meshes have different placements")
        base_id = base.build.hex()
        props = base.read(61, "native/prop-placements") if base.contains(61, "native/prop-placements") else b""
    stream_size = (component / "World/STREAML5RA.w2d").stat().st_size
    if shutil.disk_usage(output.parent).free < 50 * 1024**3 + stream_size + 256 * 1024**2:
        raise ValueError("The local connection would breach the 50 GiB reserve")

    with TemporaryDirectory(dir=output.parent, prefix=".rc7-dock-city-") as temp:
        pending = Path(temp) / "TriCityBay"
        connect_world(component, base_world, base_master, component / "roads", component / "collision.npz",
                      placement_path, pending, preconverted=True, bound_base=base_id, include_fixture=False)
        resources, components = read_road_pack(component / "roads", placement)
        native, roads = insert_converted(base_master.read_bytes(), resources, components, placement,
                                         read(pending / "connection.json"))
        (pending / "L2RA.BUN").write_bytes(native)
        from rc7_bridge_map import read_trace

        compile_map(base_world, package / "Native/original-map-textures.bin", component / "map", component / "map",
                    base_master, pending / "map-textures.bin", city_world=pending / "World", preconverted=True,
                    authored_route=read_trace()[0])

        mount = read(pending / "mount.json")
        if props and (component / PROP_BINDINGS).is_file():
            (pending / PROP_BINDINGS).write_bytes(bind_props(props, (component / PROP_BINDINGS).read_bytes()))
        appearance = (component / "appearance.bin").read_bytes()
        if (sha256(appearance).hexdigest() != original_mount["appearanceSha256"]
                or appearance[:8] != b"TCBLENS2" or appearance[8:40].hex() != original_mount["buildId"]):
            raise ValueError("Original converted city appearance differs")
        appearance = appearance[:8] + bytes.fromhex(mount["buildId"]) + appearance[40:]
        (pending / "appearance.bin").write_bytes(appearance)
        mount.update(roadMasterSha256=sha256(native).hexdigest(),
                     appearanceSha256=sha256(appearance).hexdigest(), mapSha256=digest(pending / "map-textures.bin"),
                     uniformSky=True)
        (pending / "mount.json").write_bytes(canonical(mount))
        (pending / "road-check.json").write_bytes(canonical(roads))
        pending.rename(output)
    return mount


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    build = commands.add_parser("make")
    build.add_argument("source", type=Path)
    build.add_argument("output", type=Path)
    dock = commands.add_parser("dock")
    dock.add_argument("component", type=Path)
    dock.add_argument("package", type=Path)
    dock.add_argument("output", type=Path)
    args = parser.parse_args()
    result = (make_pack(args.source, args.output) if args.action == "make"
              else dock_city(args.component, args.package, args.output))
    print(json.dumps(result))


if __name__ == "__main__":
    main()
