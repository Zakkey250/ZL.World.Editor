"""Refresh the Rainbow Bridge junction from ZL Native Undercover extraction."""

import argparse
from collections import Counter
from contextlib import closing, ExitStack
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile

import numpy as np

from compile_assembly import to_dds
from undercover_layer_rules import BARRIER_BATCHES, barrier_mask, barrier_ranges
from undercover_ramp_opening import (
    APRON_MARKING_MATERIAL, ASPHALT_MATERIAL, BRIDGE_APRON_OWNER, PARAPET_MATERIAL, align_bridge_floor,
    approach_obstacle_strips, clear_landing, divide_strip, landing_strips, mainline_merge_strips,
    merge_edge_line_strip, parapet_transitions, project_asphalt_uv, seat_apron_markings, shade_joint_asphalt,
)


JUNCTION_SECTIONS = (36789, 36826, 37189, 37218, 37226)
BRIDGE_SECTIONS = (1855, 1857, 1884, 1910, 3246, 3646)
SOURCE_SECTION_OFFSET = 32768
BARRIER_LAYERS = set(BARRIER_BATCHES.values())
AUTHORED_SCENERY = 0xFFFFFFFE
NATIVE_SCENERY = 0xFFFFFFFF
PLACEMENT_SURFACE = 10
NATIVE_SHADOW_VOLUME = 8
STATE_SIZE = 88
BRIDGE_DECK_SECTION = 1855
BRIDGE_APRON_SECTION = 1857
LANDING_RAIL_SECTION = 36789
LANDING_RAIL_MATERIAL = 0x2B1C19A4
LANDING_CONCRETE_BARRIER = 0xA062BA55


def is_authored_landing_rail(section, material, owner):
    # These four authored runs follow the two apron edges. Native guardrails
    # on the same page can cross the mouth and still need the clearance cut.
    return section == LANDING_RAIL_SECTION and material == LANDING_RAIL_MATERIAL and owner == AUTHORED_SCENERY


def is_authored_landing_hardware(section, material, owner):
    return (is_authored_landing_rail(section, material, owner)
            or (section, material, owner) == (LANDING_RAIL_SECTION, LANDING_CONCRETE_BARRIER, AUTHORED_SCENERY))


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def json_file(path):
    return json.loads(path.read_bytes())


def asset_key(asset):
    return asset["metadata"]["sourceKey"]


def role(reader, asset):
    return reader.blocks[asset["first"]][4] if asset["blocks"] else 3


def textures(reader):
    return {
        int(asset["metadata"]["sourceTextureHash"], 16): (identity, asset)
        for identity, asset in reader.assets.items()
        if asset["kind"] == 32 and not asset["metadata"]["variant"]
    }


def material_rows(bank):
    if bank[:8] != b"W2MATB1\x00" or struct.unpack_from("<I", bank, 20)[0] != STATE_SIZE:
        raise ValueError("Unsupported material bank")
    count = struct.unpack_from("<I", bank, 12)[0]
    stop = 128 + STATE_SIZE * count
    rows = {
        struct.unpack_from("<I", bank, offset)[0]: bank[offset:offset + STATE_SIZE]
        for offset in range(128, stop, STATE_SIZE)
    }
    return rows, bank[stop:]


def make_bank(original, rows, tail):
    header = bytearray(original[:128])
    struct.pack_into("<I", header, 12, len(rows))
    return bytes(header) + b"".join(rows[key] for key in sorted(rows)) + tail


def mesh_batches(path):
    raw = path.read_bytes()
    offset = 4
    count = struct.unpack_from("<I", raw)[0]
    for _ in range(count):
        flags, texture, vertices, index_count = struct.unpack_from("<4I", raw, offset)
        if index_count % 3:
            raise ValueError(f"Invalid triangle list in {path.name}")
        mapped = bool(flags >> 31)
        stride = 7 if mapped else 5
        offset += 16 + (36 if mapped else 0)
        points = np.frombuffer(raw, "<f4", vertices * stride, offset).reshape(-1, stride)
        offset += stride * vertices * 4
        indices = np.frombuffer(raw, "<u4", index_count, offset).reshape(-1, 3)
        offset += index_count * 4
        if indices.size and indices.max() >= vertices:
            raise ValueError(f"Out-of-range triangle index in {path.name}")
        yield flags & 255, texture, points, indices
    if offset != len(raw):
        raise ValueError(f"Invalid extracted page extent in {path.name}")


def bounds(positions):
    flat = positions.reshape(-1, 3)
    return (*flat.min(0).tolist(), *flat.max(0).tolist())


def face_keys(faces):
    """Triangle identity independent of winding, with submillimetre precision."""
    points = np.rint(faces["p"] * 10000).astype("<i4")
    order = np.lexsort((points[..., 2], points[..., 1], points[..., 0]), axis=1)
    return np.take_along_axis(points, order[..., None], axis=1).reshape(-1, 9)


def copy_asset(writer, reader, identity, asset):
    writer.add(asset["kind"], asset_key(asset), reader.read_id(identity), asset["metadata"],
               count=asset["count"], stride=asset["stride"], role=role(reader, asset))


def pack_aligned_bridge(bridge, pages, bridge_bank, report, stage, args, stack,
                        canonical, Writer, write_page):
    definition = json.loads(bridge.read(1, "world-definition"))
    definition["landingVisualRiseMetres"] = report["landingVisualRiseMetres"]
    new_base = stage / "base"
    writer = stack.enter_context(closing(Writer(new_base, {"inputBridge": bridge.build.hex(), **report},
                                               bridge.headers[1][160:192].hex(), definition)))
    writer.add(1, "world-definition", canonical(definition), role=3)
    for identity, asset in bridge.assets.items():
        if asset["kind"] == 1 and asset_key(asset) == "world-definition":
            continue
        metadata = asset["metadata"]
        section = metadata.get("sourceSection")
        if asset["kind"] == 21 and section in pages:
            rows = pages[section]
            limits = np.asarray([bounds(row[4]["p"]) for row in rows])
            packed = write_page(rows, limits, bridge_bank, stage / f"bridge-{section}.w2p", args.repacker, section=section)
            writer.add(21, asset_key(asset), packed, {
                **metadata, "bounds": np.r_[limits[:, :3].min(0), limits[:, 3:].max(0)].tolist(),
                "sourceMeshCount": len(rows), "sourceIndexCount": sum(row[4].size for row in rows),
                "sourceVertexCount": sum(row[4].size for row in rows),
            })
        else:
            copy_asset(writer, bridge, identity, asset)
    build = writer.finish()["buildId"]
    return new_base, build


def remove_apron_copies(deck, apron, counters):
    # Compare the two authored pages before grading, when their duplicate
    # markings and walls still share the same positions.
    apron_keys = {(material, key.tobytes()) for material, _, _, _, faces in apron for key in face_keys(faces)}
    rows = []
    for material, owner, order, lighting, faces in deck:
        if owner == BRIDGE_APRON_OWNER and material in (APRON_MARKING_MATERIAL, PARAPET_MATERIAL):
            lo, hi = faces['p'].min(axis=1), faces['p'].max(axis=1)
            local = ((lo[:, 0] < 2201.) & (hi[:, 0] > 2165.) & (lo[:, 1] < -2615.5)
                     & (hi[:, 1] > -2640.2) & (lo[:, 2] < 36.) & (hi[:, 2] > 19.))
            keys = face_keys(faces[local])
            duplicates = [(material, key.tobytes()) in apron_keys for key in keys]
            keep = np.ones(len(faces), dtype=np.bool_)
            keep[local] = ~np.asarray(duplicates, dtype=np.bool_)
            counters['duplicateApronTriangles'] += int((~keep).sum())
            faces = faces[keep]
        if len(faces):
            rows.append((material, owner, order, lighting, faces))
    return rows


def prepare_native_texture(raw_hash, is_barrier, extracted, current, aliases, materials, extra):
    alias = aliases.get(raw_hash)
    if raw_hash == 0:
        return 0
    if alias is None:
        raise ValueError(f"Junction texture {raw_hash:08x} is missing from the native conversion")
    if not is_barrier:
        return alias
    # The installed packed-world reader recognizes this semantic name for barrier
    # surfaces. Keep the original texture name and source hash in the asset metadata.
    existing = extra.get(raw_hash)
    if existing is not None:
        return existing[0]
    data, _ = to_dds((extracted / "textures" / f"{raw_hash}.texture").read_bytes())
    texture_id, asset = current[alias]
    if data != current.reader.read_id(texture_id):
        raise ValueError(f"Extracted barrier texture {raw_hash:08x} differs from the mounted source")
    salt = 0
    while True:
        candidate = hashlib.sha256(b"zl-undercover/barrierWalls\0" + struct.pack("<II", raw_hash, salt)).digest()
        typed_alias = struct.unpack_from("<I", candidate)[0]
        if typed_alias and typed_alias not in materials:
            break
        salt += 1
    meta = dict(asset["metadata"])
    source = dict(meta.get("source", {}))
    texture = dict(source.get("texture", {}))
    original = texture.get("Name", f"{raw_hash:08x}")
    texture.update(Name=f"SFX_TRACKBARRIER_{original}", OriginalName=original)
    source["texture"] = texture
    meta.update(sourceKey=f"texture/{typed_alias:08x}", sourceTextureHash=f"{typed_alias:08x}",
                nativeLayer="barrierWalls", source=source, raceBarrier=True)
    materials[typed_alias] = struct.pack("<I", typed_alias) + materials[alias][4:]
    extra[raw_hash] = typed_alias, data, meta
    return typed_alias


class MountedTextures(dict):
    def __init__(self, reader):
        super().__init__(textures(reader))
        self.reader = reader


def texture_name(index, material):
    match = index.get(material)
    if not match:
        return ""
    return match[1]["metadata"].get("source", {}).get("texture", {}).get("Name", "")


def crosses_approach(name):
    return (name.startswith(("ORG_", "OBJ_BARRIER", "OBJ_YELLOW", "OBJ_COLLISIONSIGN"))
            or "GUARDRAIL" in name or name == "ARC_STRIPMALL_SKIRTA_LR")


def build_native_rows(path, placement, extracted, city_textures, aliases, materials, extra,
                      vertex_type, place_points, opening, obstacle_opening, merge, counters):
    rows = []
    ranges = barrier_ranges(path)
    for layer, raw_hash, vertices, indices in mesh_batches(path):
        if layer in (PLACEMENT_SURFACE, NATIVE_SHADOW_VOLUME) or not indices.size:
            continue
        positions = place_points(vertices[:, [0, 2, 1]] * [1, -1, 1], placement).astype("<f4")
        faces = np.empty(indices.shape, dtype=vertex_type)
        faces["p"] = positions[indices]
        faces["uv"] = vertices[:, 3:5][indices]
        normals = np.cross(faces["p"][:, 1] - faces["p"][:, 0], faces["p"][:, 2] - faces["p"][:, 0])
        magnitude = np.linalg.norm(normals, axis=1)
        normals /= np.maximum(magnitude[:, None], 1e-8)
        normals[magnitude < 1e-8] = (0, 0, 1)
        faces["normal"] = normals[:, None, :]
        faces["color"] = 0xFFFFFFFF
        faces["sun"] = 1
        name = texture_name(city_textures, aliases.get(raw_hash))
        if name == "TRT_PAVA_02_D":
            cut = merge
        elif layer == 0:
            cut = opening
        elif layer == 4 or layer in BARRIER_LAYERS or crosses_approach(name):
            cut = obstacle_opening
        else:
            cut = ()
        walls = barrier_mask(ranges, layer, raw_hash, len(indices))
        for is_barrier, part in ((False, faces[~walls]), (True, faces[walls])):
            if cut and len(part):
                part, clipped = clear_landing(part, cut)
                counters["landingSourceTrianglesCut"] += clipped
            if not len(part):
                continue
            mat = prepare_native_texture(raw_hash, is_barrier, extracted, city_textures, aliases, materials, extra)
            blend = bool(mat and struct.unpack_from("<I", materials[mat], 8)[0])
            rows.append((mat, NATIVE_SCENERY, int(blend), bytes(64), part))
            if is_barrier:
                counters["barrierTriangles"] += len(part)
    return rows


def restore_merge_paving(rows, city_textures, counters):
    stripe = merge_edge_line_strip()
    pavement = [r for r in rows if texture_name(city_textures, r[0]) == 'TRN_PAVB_01_D']
    if not pavement:
        raise ValueError('The native merge pavement is missing')
    reference = np.concatenate([r[4] for r in pavement])
    repaired = []
    for material, owner, order, lighting, faces in rows:
        if texture_name(city_textures, material) == 'TRN_WL_02_D':
            faces, inside, clipped = divide_strip(faces, stripe, retain_inside=True)
            if len(inside):
                project_asphalt_uv(inside, reference)
                repaired.append((*pavement[0][:4], inside))
                counters['mergeStripeTrianglesRetextured'] += clipped
        if len(faces):
            repaired.append((material, owner, order, lighting, faces))
    return repaired


def restore_authored_rows(rows, authored, bridge_keys, city_aliases, opening, section,
                          bridge_textures, city_textures, counters):
    for material, owner, order, lighting, faces in authored:
        if owner != AUTHORED_SCENERY:
            continue
        surviving = np.fromiter(
            ((material, key.tobytes()) not in bridge_keys for key in face_keys(faces)),
            dtype=np.bool_, count=len(faces))
        counters["duplicateBridgeTriangles"] += int((~surviving).sum())
        if surviving.any():
            retained = faces[surviving]
            name = texture_name(bridge_textures, material) or texture_name(city_textures, city_aliases.get(material))
            if crosses_approach(name) and not is_authored_landing_hardware(section, material, owner):
                retained, clipped = clear_landing(retained, opening)
                counters["landingAuthoredTrianglesCut"] += clipped
            if not len(retained):
                continue
            rows.append((city_aliases.get(material, material), owner, order, lighting, retained))
            counters["placedFixtureTriangles"] += len(retained)


def mounted_location(root):
    index = root / "W2CMWPublic" / "installation.json"
    doc = json_file(index)
    generation = index.parent / "generations" / doc["generation"]
    return doc, generation


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("extract", "mount", "authored", "bridge-resources", "engine", "repacker", "output", "report"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    args = parser.parse_args()
    sys.path.insert(0, str(args.engine.resolve()))
    from bundle import canonical, Reader, Writer
    from rc7_bridge_scenery import VERTEX, draw_rows, write_page
    from tri_city_bay import place_points

    ledger_path = args.extract / "world.json"
    ledger = json_file(ledger_path)
    if ledger["format"] != "zl-world-mesh@1" or ledger["sourceGame"] != "undercover":
        raise ValueError("Provide a ZL Native Undercover extraction")
    if args.output.exists():
        raise FileExistsError(args.output)

    install, current_root = mounted_location(args.mount)
    _, authored_root = mounted_location(args.authored)
    with ExitStack() as stack:
        city_path = current_root / "Components/TriCityBay"
        city = stack.enter_context(closing(Reader(city_path / "World")))
        authored = stack.enter_context(closing(Reader(authored_root / "Components/TriCityBay/World")))
        bridge = stack.enter_context(closing(Reader(current_root / "World")))
        bridge_resources = stack.enter_context(closing(Reader(args.bridge_resources)))
        placement = json.loads(city.read(1, "world-definition"))
        authored_placement = json.loads(authored.read(1, "world-definition"))
        for key in ("translation", "yawDegrees"):
            if placement[key] != authored_placement[key]:
                raise ValueError(f"Junction source placement changed: {key}")
        sources = json_file(authored.root / "L5RA.symbols.json")["sourceManifest"]["files"]
        if not all(sources["TRACKS/" + file] == value.lower() for file, value in ledger["sourceHashes"].items()):
            raise ValueError("Undercover extraction source hashes differ from the mounted city")

        city_textures = MountedTextures(city)
        aliases = {
            int(asset["metadata"]["nativeTextureHash"], 16): key for key, (_, asset) in city_textures.items()
            if "nativeTextureHash" in asset["metadata"] and not asset["metadata"].get("nativeLayer")
        }
        authored_aliases = {}
        for key, (_, asset) in textures(authored).items():
            source = asset["metadata"].get("ucTexture", "")
            if len(source) == 8 and int(source, 16) in aliases:
                authored_aliases[key] = aliases[int(source, 16)]
        city_bank = city.read(11, "effective-materials")
        material_specs, tail = material_rows(city_bank)
        bridge_specs, _ = material_rows(bridge_resources.read(11, "effective-materials"))
        bridge_textures = textures(bridge)
        reference_textures = textures(bridge_resources)
        extra_textures = {}
        counters = Counter()

        bridge_keys = set()
        landing_faces = []
        required = set()
        bridge_pages = {section: list(draw_rows(bridge.read(21, f"section/{section}")))
                        for section in (BRIDGE_DECK_SECTION, BRIDGE_APRON_SECTION)}
        deck = bridge_pages[BRIDGE_DECK_SECTION]
        apron = bridge_pages[BRIDGE_APRON_SECTION]
        bridge_asphalt = np.concatenate([row[4]["p"] for row in deck if row[0] == ASPHALT_MATERIAL])
        for section in BRIDGE_SECTIONS:
            for material, _, _, _, faces in draw_rows(bridge.read(21, f"section/{section}")):
                required.add(material)
                bridge_keys.update((material, key.tobytes()) for key in face_keys(faces))
                if section in bridge_pages and material == ASPHALT_MATERIAL:
                    landing_faces.append(faces["p"])
        opening = landing_strips(np.concatenate(landing_faces))
        merge = mainline_merge_strips()
        obstacle_opening = [*approach_obstacle_strips(opening), *merge]
        deck = remove_apron_copies(deck, apron, counters)
        bridge_pages[BRIDGE_DECK_SECTION] = deck
        rise = align_bridge_floor(deck, bridge_asphalt, city_path / "collision.wmc")
        shade_joint_asphalt(deck, deck=True)
        shade_joint_asphalt(apron, deck=False)
        counters['adjustedApronMarkingVertices'] = seat_apron_markings(apron)
        taper = parapet_transitions(apron, VERTEX)
        wall_style = next(row for row in apron if row[0] == PARAPET_MATERIAL)
        apron.append((*wall_style[:4], taper))
        counters['parapetTransitionTriangles'] = len(taper)
        pages = {}
        extracted_pages = {page["id"]: page["file"] for page in ledger["pages"]}
        for section in JUNCTION_SECTIONS:
            path = args.extract / extracted_pages[section - SOURCE_SECTION_OFFSET]
            rows = build_native_rows(path, placement, args.extract, city_textures, aliases,
                                     material_specs, extra_textures, VERTEX, place_points,
                                     opening, obstacle_opening, merge, counters)
            if section == 37189:
                rows = restore_merge_paving(rows, city_textures, counters)
            restore_authored_rows(rows, draw_rows(authored.read(21, f"section/{section}")),
                                  bridge_keys, authored_aliases, obstacle_opening, section, reference_textures,
                                  city_textures, counters)
            required.update(row[0] for row in rows)
            pages[section] = rows

        recovered = {}
        for needed in sorted(required - {0} - city_textures.keys() - bridge_textures.keys()
                             - {row[0] for row in extra_textures.values()}):
            if needed not in reference_textures or needed not in bridge_specs:
                raise ValueError(f"Unresolved junction texture {needed:08x}")
            identity, asset = reference_textures[needed]
            meta = dict(asset["metadata"], sourceKey=f"texture/{needed:08x}")
            recovered[needed] = bridge_resources.read_id(identity), meta
            material_specs[needed] = bridge_specs[needed]

        bank = make_bank(city_bank, material_specs, tail)
        report = {"nativeExtractor": ledger["extractorVersion"], "sourceHashes": ledger["sourceHashes"],
                  "inputCity": city.build.hex(), "placement": {k:placement[k] for k in ("translation","yawDegrees")},
                  "modifiedSections": list(JUNCTION_SECTIONS), "counts": dict(counters),
                  "landingLimits": [opening[0].near, opening[-1].far],
                  "modifiedBridgeSections": list(bridge_pages), "landingVisualRiseMetres":rise,
                  "nativeBarrierTextures": {f"{key:08x}": row[2]["source"]["texture"]["OriginalName"]
                                            for key, row in extra_textures.items()},
                  "recoveredBridgeTextures": [f"{key:08x}" for key in recovered]}
        with tempfile.TemporaryDirectory(prefix="zl-undercover-junction-") as scratch:
            stage = Path(scratch)
            bridge_bank = bridge.read(11, "effective-materials")
            new_base, base_build = pack_aligned_bridge(bridge, bridge_pages, bridge_bank, report, stage, args,
                                                       stack, canonical, Writer, write_page)
            gen = Path("W2CMWPublic/generations") / base_build
            target_city = args.output / gen / "Components/TriCityBay"
            definition = {**placement, "baseBuildId":base_build, "undercoverJunction":report}
            shutil.copytree(new_base, args.output / gen / "World")
            replacements = {}
            for section, rows in pages.items():
                extents = np.asarray([bounds(row[4]["p"]) for row in rows])
                data = write_page(rows, extents.tolist(), bank, stage / f"{section}.w2p", args.repacker,
                                  section=section)
                replacements[section] = (data, {
                    "sourceSection":section, "ucSourceSection":section - SOURCE_SECTION_OFFSET,
                    "sourceMeshCount":len(rows), "sourceIndexCount":sum(row[4].size for row in rows),
                    "bounds":np.r_[extents[:,:3].min(0),extents[:,3:].max(0)].tolist(),
                    "nativeExtractorVersion":ledger["extractorVersion"],
                })
            writer = stack.enter_context(closing(Writer(target_city / "World", report, city.headers[1][160:192].hex(), definition)))
            writer.add(1, "world-definition", canonical(definition), role=3)
            writer.add(11, "effective-materials", bank, role=3)
            for identity, asset in city.assets.items():
                if asset["kind"] in (1, 11) or (asset["kind"] == 21 and asset["metadata"]["sourceSection"] in replacements):
                    continue
                copy_asset(writer, city, identity, asset)
            for section, (data, metadata) in replacements.items():
                writer.add(21, f"section/{section}", data, metadata, dependencies=[(3, 11, "effective-materials")])
            for alias, data, metadata in extra_textures.values():
                writer.add(32, f"texture/{alias:08x}", data, metadata)
            for material, (data, metadata) in recovered.items():
                writer.add(32, f"texture/{material:08x}", data, metadata)
            built=writer.finish()

        shutil.copytree(args.mount / "TRACKS", args.output / "TRACKS", copy_function=os.link)
        os.link(city_path / "collision.wmc", target_city / "collision.wmc")
        mount = json_file(city_path / "mount.json")
        mount.update(buildId=built["buildId"], baseBuildId=base_build,
                     indexSha256=digest(target_city / "World/L5RA.w2i"))
        (target_city / "mount.json").write_bytes(canonical(mount))
        install.update(generation=base_build, indexSha256=digest(args.output / gen / "World/L5RA.w2i"))
        install["components"]["TriCityBay"] = digest(target_city / "mount.json")
        (args.output / "W2CMWPublic/installation.json").write_bytes(canonical(install))
        report["buildId"] = built["buildId"]
        report["baseBuildId"] = base_build
        args.report.write_bytes(canonical(report))
        print(json.dumps(report, ensure_ascii=False))


if __name__ == "__main__":
    main()

