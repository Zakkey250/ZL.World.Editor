"""Validate, pack, and prepare an MW export plan from the editable KANTO source."""
import argparse
import base64
from hashlib import sha256
import json
from pathlib import Path, PurePosixPath
import struct
from zipfile import ZIP_DEFLATED, ZipFile


ROOT = "KANTO_9tiles_codex/"
TILES = {f"KANTO_X{x}-{x+2}_Y{y}-{y+2}.zlworld" for x in (3, 5, 7) for y in (2, 4, 6)}


def data(archive, name):
    return json.loads(archive.read(ROOT + "data/" + name + ".json"))


def check_tile(project, entry):
    with ZipFile(project) as tile:
        if tile.getinfo("scene.json").file_size > 128 << 20:
            raise ValueError(f"{project.name}: scene.json exceeds 128 MiB")
        scene = json.loads(tile.read("scene.json"))
    nodes = [obj for obj in scene["objects"] if obj["id"] == entry["instance"]]
    if len(nodes) != 1 or not nodes[0]["type"].endswith("04_signs_props"):
        raise ValueError(f"{project.name}: missing baked prop model")
    instance = nodes[0]
    if any(instance.get(key, 0) != value for key, value in entry["placement"].items()):
        raise ValueError(f"{project.name}: baked prop placement has changed")
    expected = scene["models"][instance["type"]]["data"]
    if sha256(base64.b64decode(expected, validate=True)).hexdigest() != entry["sha256"]:
        raise ValueError(f"{project.name}: baked props have changed. Rebuild the fixture tables.")


def check_labels(raw, total):
    groups, = struct.unpack_from("<I", raw)
    offset = 4
    owners = set()
    used_groups = set()
    for _ in range(groups):
        node, primitive, count = struct.unpack_from("<III", raw, offset)
        offset += 12
        end = offset + count*8
        if not count or end > len(raw) or (node, primitive) in used_groups:
            raise ValueError("Invalid fixture ownership group")
        used_groups.add((node, primitive))
        previous = -1
        for face, ordinal in struct.iter_unpack("<II", raw[offset:end]):
            if ordinal >= total or face <= previous:
                raise ValueError("Invalid fixture triangle ordinal")
            previous = face
            owners.add(ordinal)
        offset = end
    if offset != len(raw):
        raise ValueError("Trailing bytes in fixture ownership table")
    return owners


def verify(archive, projects):
    members = archive.namelist()
    if len(members) != len(set(members)) or any(
            not member.startswith(ROOT) or ".." in PurePosixPath(member).parts or "\\" in member
            for member in members):
        raise ValueError("Invalid or duplicate KANTO resource path")
    catalog = data(archive, "movable-props")
    if (catalog["schema"] != 2 or set(catalog["tiles"]) != TILES or
            set(catalog["models"]) != set(catalog["families"]) or
            not set(catalog["families"].values()) <= set(catalog["physics"])):
        raise ValueError("Incompatible KANTO authoring catalogue")
    for material in data(archive, "materials"):
        for channel in ("texture", "normal", "nightEmissive"):
            if channel in material:
                archive.getinfo(ROOT + material[channel])
    count = len(catalog["props"])
    checked = {}
    visited = set()
    for tile, entry in sorted(catalog["tiles"].items()):
        check_tile(projects / tile, entry)
        path = f"data/fixture-owners/{Path(tile).stem}.bin"
        if path != entry["ownerTable"]:
            raise ValueError(f"{tile}: fixture ownership table does not match its file name")
        owners = check_labels(archive.read(ROOT + path), count)
        if owners & visited:
            raise ValueError(f"{tile}: a fixture is owned by multiple tiles")
        visited.update(owners)
        checked[tile] = len(owners)
    if count != len(visited):
        raise ValueError("Some fixtures have no baked triangles")
    return checked


def pack(source, destination):
    if source.name != ROOT.rstrip("/"):
        raise ValueError(f"Select the extracted {ROOT.rstrip('/')} directory")
    if destination.resolve().is_relative_to(source.resolve()):
        raise ValueError("Write the ZIP beside the extracted directory")
    with ZipFile(destination, "x", compression=ZIP_DEFLATED, compresslevel=3) as archive:
        for path in sorted(source.rglob("*")):
            relative = path.relative_to(source)
            if path.is_file() and "__pycache__" not in relative.parts and not path.is_symlink():
                archive.write(path, ROOT + relative.as_posix())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    pack_args = commands.add_parser("pack", help="Pack the edited, extracted resource directory")
    for key in ("source", "destination"):
        pack_args.add_argument(key, type=Path)
    for cmd in ("verify", "plan"):
        reader = commands.add_parser(cmd)
        for key in ("archive", "projects"):
            reader.add_argument(key, type=Path)
        if cmd == "plan":
            reader.add_argument("base", type=Path, help="The destination test copy's original TRACKS/L2RA.BUN")
            reader.add_argument("destination", type=Path)
    args = parser.parse_args()
    if args.command == "pack":
        pack(args.source, args.destination)
        return
    with ZipFile(args.archive) as archive:
        checked = verify(archive, args.projects)
        if args.command == "plan":
            base = args.base.resolve(strict=True)
            if base.name.lower() != "l2ra.bun":
                raise ValueError("MW export requires the original L2RA.BUN")
            settings = data(archive, "mw-export-settings")
            tiles = [str((args.projects / name).resolve()) for name in checked]
            request = dict(settings, mode="mw-replacement-package", assemblies=[],
                           carp=data(archive, "carp_network"), mapngProjects=tiles,
                           mapngMaterials=str(args.archive.resolve()))
            plan = dict(targetBase=str(base), request=request)
            args.destination.write_text(json.dumps(plan, ensure_ascii=False, separators=(",", ":")), encoding="utf8")
    print(json.dumps(dict(tiles=checked, movableProps=sum(checked.values())), indent=2))


if __name__ == "__main__":
    main()
