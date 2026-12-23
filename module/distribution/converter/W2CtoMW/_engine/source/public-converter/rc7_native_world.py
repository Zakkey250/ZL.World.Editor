"""Apply the authored road and collision edits to a fresh local conversion."""

from contextlib import closing
import json
from pathlib import Path
import shutil
import struct
import sys
from tempfile import TemporaryDirectory
import zlib

import numpy as np

from bundle import Reader, canonical
from component_install import CITY, PACKED_WORLD, UNITED, digest
from rc7_bridge_map import verify_trace
from rc7_collision_layout import (anchored_faces, checked_replay, connector_collision,
                                  correct_city_ground_materials, moved_faces, remove_saved_faces)
from rc7_layout import apply_layout, digest as payload_digest
from rc7_ocean import bake_coverage
from rc7_route_repairs import collision_records
from rc7_saved_scenery import bake_saved_scenery, source_page_identity, write_edited_world


RECIPES = Path(__file__).with_name("rc7-native")
PROJECT_SHA = "31da1dcc979d8a6e816f7b4c9253be0a2530ad343ddf5c420c6cf6b50d316170"
FOLLOWUP_SHA = "f45a5831230ee6f8b111519571c11bb28624ce775c8cb3901a0a501a63d6e855"
ROAD = "TRACKS/L2RA.BUN"
RESERVE = 50 * 1024**3


def compressed_recipe(path):
    return json.loads(zlib.decompress(path.read_bytes()))


def rebuild_native(edition, road, base, city, recipes, movement, united=None):
    if (edition == "united") != (united is not None):
        raise ValueError("The selected edition and United collision source differ")
    road_recipe = compressed_recipe(recipes / f"r9-{edition}-layout-recipe.json.z")
    base_recipe = compressed_recipe(recipes / f"r9-base-collision-{edition}.json.z")
    moved = moved_faces(base, movement)
    stock, _ = collision_records(base)
    junctions = anchored_faces(np.concatenate((stock, moved)), base_recipe["junctions"], base_recipe["controlPoints"])
    with np.load(recipes / f"r9-connector-collision-{edition}.npz", allow_pickle=False) as connector:
        city_output = connector_collision(city, base, connector)
    surface_recipe = compressed_recipe(recipes / "tricity-ground-materials.json.z")
    city_output = correct_city_ground_materials(city_output, surface_recipe[edition])
    outputs = {"roads": apply_layout(road, road_recipe),
               "baseCollision": checked_replay(base, base_recipe, np.concatenate((moved, junctions))),
               "triCityBayCollision": city_output}
    if united is not None:
        edited = checked_replay(united, compressed_recipe(recipes / "r9-united-collision.json.z"))
        outputs["unitedCollision"] = remove_saved_faces(edited, json.loads((recipes / "rc7fix-collision.json").read_bytes()))
    return outputs


def rewrite_world(world, identity, changes, replacements=None, baked=None, **edits):
    needed = sum((world / leaf).stat().st_size for leaf in PACKED_WORLD)
    if shutil.disk_usage(world).free < RESERVE + needed + 128 * 1024**2:
        raise ValueError("Insufficient room to apply the authored RC7 world edits")
    with TemporaryDirectory(dir=world.parent, prefix=".rc7-authored-") as folder:
        pending = Path(folder) / "World"
        result = write_edited_world(world, baked, pending, identity,
                                    definition_changes=changes, replacements=replacements, **edits)
        for leaf in PACKED_WORLD:
            (pending / leaf).replace(world / leaf)
    return result


def geometry_baker():
    from build_world import PROJECT

    if getattr(sys, "frozen", False):
        return Path(__file__).with_name("bin") / "BakeRc7Geometry.exe"
    return PROJECT / "evidence/rc7-20261202/BakeRc7Geometry.exe"


def bake_followup(world, name, recipes, work):
    from build_world import REPACKER

    recipe = compressed_recipe(recipes / f"rc7fix-{name}.json.z")
    work.mkdir()
    baked = bake_saved_scenery(world, name, recipe, work, baker=geometry_baker(), repacker=REPACKER)
    rows = json.loads((baked / "geometry.json").read_bytes())
    expected = {"united": {28014: (9573, 2213)}, "city": {35682: (30, 30), 35683: (30, 30)}}
    if {r["section"]: (r["beforeTriangles"], r["triangles"]) for r in rows} != expected[name]:
        raise ValueError(f"The local {name} geometry does not reproduce the RC7fix selections")
    return baked, rows


def bake_base_scenery(world, edition, recipes, work, *, city_world=None, united_world=None):
    from build_world import REPACKER

    scopes = compressed_recipe(recipes / "base-scenery.json.z")
    selected = set(scopes[edition])
    subtractions = {int(section): choices for section, choices in
                    compressed_recipe(recipes / "base-subtractions.json.z")[edition].items()}
    variants = scopes["qualities"]
    with closing(Reader(world)) as source:
        quality = json.loads(source.read(1, "world-definition"))["quality"].casefold()
        variants = sorted(variants.items(), key=lambda row: row[0] != quality)
        inputs = {section: source_page_identity(source.read(21, f"section/{section}"))
                  for section in sorted(selected | subtractions.keys())}
    matched, groups, faces, sections = {}, {}, {}, []
    for _, recipe in variants:
        scope = {n for n in selected - matched.keys() if recipe["sourcePages"][str(n)] == inputs[n]}
        matched.update({n: inputs[n] for n in scope})
        sections.extend(row for row in recipe["pages"] if row["section"] in scope)
        for row in recipe["edits"]["faces"]:
            key = tuple(row["id"])
            if key[0] in scope:
                faces[key] = row
        for name, members in recipe["edits"]["groups"].items():
            groups.setdefault(name, []).extend(row for row in members if row[0] in scope)
    if matched.keys() != selected:
        missing = sorted(selected - matched.keys())
        raise ValueError(f"The local RC7 edit sources differ for sections {missing}")
    for section, choices in sorted(subtractions.items()):
        match = next((choice for choice in choices if choice["signature"] == inputs[section]), None)
        if match is None:
            raise ValueError(f"The local RC7 closure source differs for section {section}")
        if match["faces"]:
            matched[section] = inputs[section]
            sections.append({"section": section, "hidden": [], "rewrite": True})
            for row in match["faces"]:
                faces[tuple(row["id"])] = row
    template = variants[0][1]["edits"]
    recipe = {"sourcePages": {str(n): identity for n, identity in matched.items()},
              "pages": sorted(sections, key=lambda row: row["section"]),
              "edits": {**template, "faces": [faces[key] for key in sorted(faces)],
                        "groups": {k: v for k, v in groups.items() if v}, "removedSections": []}}
    baked = bake_saved_scenery(world, "W2C", recipe, work, baker=geometry_baker(), repacker=REPACKER)
    from rc7_bridge_scenery import bake_bridge, bake_coastal_scenery
    from rc7_connector_scenery import bake_rockport_connector
    from rc7_san_juan_scenery import bake_entrance

    bake_entrance(world, recipes, baked, REPACKER)
    bake_bridge(world, recipes, baked, REPACKER)
    bake_coastal_scenery(world, edition, recipes, baked, REPACKER)
    bake_rockport_connector(world, recipes, baked, REPACKER, city=city_world, united=united_world is not None)
    if united_world is not None:
        from rc7_viaduct import bake_viaduct

        bake_viaduct(world, united_world, baked, REPACKER)
    return baked


def rewrite_city_scenery(city, identity, changes, replacements, omissions, recipes, base_world, sites):
    from build_world import REPACKER
    from rc7_bridge_scenery import VERTEX, draw_rows, write_page
    from rc7_coastal_lod import build as build_coast
    from rc7_connector_scenery import read_connector_recipe, replay_connector

    recipe = compressed_recipe(recipes / "city-scenery.json.z")
    clipped = compressed_recipe(recipes / "city-clipped-draws.json.z")
    connector, authored = read_connector_recipe(recipes)
    junction, junction_models = read_connector_recipe(recipes, "tricity-junction")
    world = city / "World"
    with TemporaryDirectory(dir=city, prefix=".city-scenery-") as folder:
        baked = bake_saved_scenery(world, "TriCityBay", recipe, Path(folder),
                                  baker=geometry_baker(), repacker=REPACKER)
        receipt_path = baked / "geometry.json"
        receipts = json.loads(receipt_path.read_bytes())
        by_section = {row["section"]: row for row in receipts}
        with closing(Reader(world)) as source, closing(Reader(base_world)) as base:
            bank = source.read(11, "effective-materials")

            def read_model(primary, asset):
                return (base if primary else source).read(22, asset)

            def read_base(section):
                return base.read(21, f"section/{section}")

            def read_city(section):
                return source.read(21, f"section/{section}")

            for key, plan in clipped.items():
                section = int(key)
                page = source.read(21, f"section/{section}")
                if source_page_identity(page) != plan["source"]:
                    raise ValueError(f"The local TriCityBay clipping source differs for section {section}")
                original = list(draw_rows(page))
                draws = []
                for material, owner, pass_id, light, faces in plan["draws"]:
                    triangles = np.asarray([original[draw][4][index] for draw, index in faces], dtype=VERTEX)
                    draws.append((material, owner, pass_id, bytes.fromhex(light), triangles))
                destination = baked / f"section-{section}.w2p"
                pending = destination.with_suffix(".new")
                data = write_page(draws, plan["bounds"], bank, pending, REPACKER, section=section)
                fingerprint = payload_digest(data)
                if fingerprint != plan["sha256"]:
                    raise ValueError(f"The generated TriCityBay clip differs for section {section}")
                pending.replace(destination)
                indices, draw_count = struct.unpack_from("<2I", data, 28)
                by_section[section].update(sha256=fingerprint, triangles=indices // 3, draws=draw_count)
            for key, plan in connector.items():
                section = int(key)
                page = source.read(21, f"section/{section}")
                destination = baked / f"section-{section}.w2p"
                pending = destination.with_name(f"section-{section}.pending.w2p")
                by_section[section] = replay_connector(page, bank, plan, authored, pending, REPACKER,
                                                      section, read_model=read_model)
                pending.replace(destination)
            for key, plan in junction.items():
                section = int(key)
                destination = baked / f"section-{section}.w2p"
                pending = destination.with_suffix(".new")
                replay = replay_connector(destination.read_bytes(), bank, plan, junction_models, pending,
                                          REPACKER, section, read_source=read_base, read_model=read_model,
                                          read_city=read_city)
                pending.replace(destination)
                by_section[section].update({k: replay[k] for k in ("sha256", "triangles", "draws")})
        edited, rows = bake_followup(world, "city", recipes, Path(folder) / "rc7fix")
        for row in rows:
            section = row["section"]
            if section in by_section:
                raise ValueError("Two saved edits target the same TriCityBay section")
            page = f"section-{section}.w2p"
            (edited / page).replace(baked / page)
            by_section[section] = row
        receipt_path.write_bytes(canonical(list(by_section.values())))
        coast = build_coast(base_world, world, recipes, PROJECT_SHA, baked)
        coast[51, "environment/map-sites"] = sites
        return rewrite_world(world, identity, changes, replacements, baked,
                             additions=coast, omissions=omissions, drop_definition=("embeddedBridge",))


def replay_props(catalog, recipe):
    magic, count = struct.unpack_from("<4sI", catalog)
    if magic != b"WMP1" or len(catalog) != 8 + count * 64 or recipe["schema"] != 1:
        raise ValueError("The local catalog cannot identify the authored prop edits")
    selected = set(recipe["remove"]) | {row["source"] for row in recipe["place"]}
    resolved = {}
    for ordinal in range(count):
        start = 8 + 64 * ordinal
        identity = payload_digest(catalog[start:start + 40] + catalog[start + 44:start + 64])
        if identity in selected:
            if identity in resolved:
                raise ValueError("An authored prop maps to multiple local placements")
            resolved[identity] = ordinal
    if resolved.keys() != selected:
        raise ValueError("The local prop catalog is missing an authored placement")
    return canonical({"schema": 1, "sourceCatalogSha256": payload_digest(catalog),
                      "remove": sorted(resolved[key] for key in recipe["remove"]),
                      "place": [{"template": resolved[row["source"]], "transform": row["transform"]}
                                for row in recipe["place"]]}) + b"\n"


def replay_visibility(raw, recipe, edition):
    plan = recipe["editions"][edition]
    if payload_digest(raw) != plan["sourceSha256"]:
        raise ValueError("The original visibility polygons differ from the saved San Juan edit")
    zones = json.loads(raw)
    matrix = np.asarray(recipe["matrix"])
    offset = np.asarray(recipe["offset"])
    origin = np.array([6016, -546])
    for zone in zones:
        section = zone["section"]
        if 5001 <= section <= 5032:
            zone["polygon"] = ((np.asarray(zone["polygon"]) - origin) @ matrix + offset + origin).tolist()
        changes = plan["zones"].get(str(section))
        if changes:
            zone["visible"] = sorted((set(zone["visible"]) - set(changes["remove"])) | set(changes["add"]))
    payload = canonical(zones)
    if payload_digest(payload) != plan["targetSha256"]:
        raise ValueError("The generated San Juan visibility graph differs")
    return payload


def apply_native_world(package, components, *, recipes=RECIPES, baked=None):
    """Bind verified native road and collision results before freezing the package manifest."""
    city = components[CITY]
    united = components.get(UNITED)
    edition = "united" if united else "standard"
    world = package / "World"
    with closing(Reader(world)) as base:
        previous = base.build.hex()
        original_collision = base.read(60, "collision")
        visibility = base.read(51, "environment/visibility")
        calibration = json.loads(base.read(71, "world-and-radar-calibration"))
        props = base.read(61, "native/prop-placements") if united and base.contains(61, "native/prop-placements") else None
        ocean = bake_coverage(base, baked, recipes)
    movement = compressed_recipe(recipes / "san-juan-collision.json.z")
    native = rebuild_native(edition, (city / "L2RA.BUN").read_bytes(), original_collision,
                            (city / "collision.wmc").read_bytes(), recipes, movement,
                            (united / "collision.wmc").read_bytes() if united else None)
    road = native["roads"]
    verify_trace(road, recipes)
    road_sha = payload_digest(road)
    mask = (recipes / "ocean-mask.txt").read_bytes()
    sites = (recipes / "tricity-map-sites.json").read_bytes()
    identity = payload_digest(canonical({**{key: payload_digest(data) for key, data in native.items()},
                                         "oceanMask": payload_digest(mask), "mapSites": payload_digest(sites),
                                         "followup": FOLLOWUP_SHA}))
    authored = {"authoredProjectSha256": PROJECT_SHA, "followupProjectSha256": FOLLOWUP_SHA}
    visibility = replay_visibility(visibility, json.loads((recipes / "visibility-edits.json").read_bytes()), edition)
    replacements = {(60, "collision"): native["baseCollision"], (63, "native-core/" + ROAD): road,
                    (51, "environment/visibility"): visibility}
    if united and props is not None:
        replacements[61, "native/rc7-prop-edits"] = replay_props(props, compressed_recipe(recipes / "united-prop-edits.json.z"))
    base = rewrite_world(world, identity, authored, replacements, baked,
                         additions={(51, "environment/ocean-mask"): mask,
                                    (51, "environment/ocean-coverage"): ocean})
    (package / "Core" / ROAD).write_bytes(road)
    (city / "L2RA.BUN").write_bytes(road)
    mounted_city = json.loads((city / "mount.json").read_bytes())
    if mounted_city["baseBuildId"] != previous:
        raise ValueError("The generated connector belongs to another base world")
    with closing(Reader(city / "World")) as component:
        prototype = json.loads(component.read(1, "world-definition"))["embeddedBridge"]
        section = prototype["section"]
        omissions = {(21, f"section/{section}"), (99, "audit/bridge-route")}
        omissions.update((32, key) for asset in component.assets.values()
                         if asset["kind"] == 32 and (key := asset["metadata"]["sourceKey"]).startswith("texture/7d1b"))
    bridge = {"packedBridgeDetail": True,
              "packedPanoramaVisibility": {"bounds": [-4750, -8850, 9250, 5150], "sections": [1855, 3246]}}
    replacements = {}
    from rc7_undercover_pack import PROP_BINDINGS
    definition_changes = {**authored, **bridge, "baseBuildId": base["buildId"]}
    if (city / PROP_BINDINGS).is_file():
        replacements[61, "native/uc-prop-placements"] = (city / PROP_BINDINGS).read_bytes()
        bound = rewrite_city_scenery(city, identity, definition_changes, replacements, omissions, recipes, world, sites)
    else:
        from rc7_coastal_lod import build as build_coast

        with TemporaryDirectory(dir=city, prefix=".rc7fix-") as work:
            edits, _ = bake_followup(city / "World", "city", recipes, Path(work) / "edits")
            coast = build_coast(world, city / "World", recipes, PROJECT_SHA, edits)
            coast[51, "environment/map-sites"] = sites
            bound = rewrite_world(city / "World", identity, definition_changes, replacements, edits,
                                  additions=coast, omissions=omissions, drop_definition=("embeddedBridge",))
    appearance_path = city / "appearance.bin"
    appearance = appearance_path.read_bytes()
    if appearance[:8] != b"TCBLENS2" or appearance[8:40].hex() != mounted_city["buildId"]:
        raise ValueError("TriCityBay appearance belongs to another generated world")
    appearance_path.write_bytes(appearance[:8] + bytes.fromhex(bound["buildId"]) + appearance[40:])
    city_collision = city / "collision.wmc"
    city_collision.write_bytes(native["triCityBayCollision"])
    mounted_city.update(bound, baseBuildId=base["buildId"], roadMasterSha256=road_sha,
                        appearanceSha256=digest(appearance_path), collisionSha256=digest(city_collision))
    (city / "mount.json").write_bytes(canonical(mounted_city))
    if united:
        descriptor = united / "mount.json"
        mount = json.loads(descriptor.read_bytes())
        if mount["baseBuildId"] != previous:
            raise ValueError("The generated United world belongs to another base world")
        with TemporaryDirectory(dir=united, prefix=".rc7fix-") as work:
            edits, _ = bake_followup(united / "World", "united", recipes, Path(work) / "edits")
            bound_united = rewrite_world(united / "World", identity,
                                         {**authored, "baseBuildId": base["buildId"]}, baked=edits)
        collision = united / "collision.wmc"
        collision.write_bytes(native["unitedCollision"])
        from san_juan_map import build as move_san_juan_map

        map_path = united / "map-textures.bin"
        original_map = map_path.read_bytes()
        author_roads = json.loads((recipes / "san-juan-map.json").read_bytes())
        with TemporaryDirectory(dir=united, prefix=".san-juan-map-") as folder:
            updated = Path(folder) / map_path.name
            map_report = move_san_juan_map(original_map, original_map, road, author_roads, calibration,
                                          updated, source_sha=mount["mapSha256"])
            updated.replace(map_path)
        mount.update(bound_united, baseBuildId=base["buildId"], roadMasterSha256=road_sha,
                     collisionSha256=digest(collision), cityBuildId=mounted_city["buildId"],
                     mapSha256=map_report["sha256"])
        descriptor.write_bytes(canonical(mount))
    manifest = package / "package.json"
    package_info = json.loads(manifest.read_bytes())
    package_info["buildId"] = base["buildId"]
    for row in package_info["files"]:
        name = row["path"]
        if name == "Core/" + ROAD or name.startswith("World/"):
            path = package / name
            row.update(bytes=path.stat().st_size, sha256=digest(path))
    manifest.write_bytes(canonical(package_info))
    return base["buildId"]
