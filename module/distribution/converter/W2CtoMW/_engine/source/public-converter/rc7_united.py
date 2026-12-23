"""Compile World United from the compatible local originals."""

from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
import sys

from bundle import Reader, canonical
from compile_world_united_collision import compile_addon
from compile_world_united_mesh import REPACKER, digest, trial_build
from convert import PROJECT, SOURCE_COMPILER
from rc7_route_repairs import repair_united_palmont
from rc7_saved_scenery import UNITED_RECIPE, bake_saved_scenery, united_recipe, write_edited_world
from source_ir import model
from tri_city_connection import physics_axes
from united_weather import weather_records
from world_united_map import prepare
from world_united_roads import REGIONS, compose, load_edge_selection
from world_united_scenery import matching_sections, placements, sections


LOCATION = Path(__file__).resolve().parent
BUILD_STAGES = {"models": 0x80134000, "textures": 0xB3300000}
MEMBER_CAP = 128 * 1024**2
RECORD_CAP = 64 * 1024**2


def receive(stream, count):
    data = stream.read(count)
    if len(data) != count:
        raise ValueError("The World United asset importer stopped before completing a record.")
    return data


def source_importer():
    if getattr(sys, "frozen", False):
        return [str(LOCATION / "bin/SourceWorld.exe")]
    return ["dotnet", str(SOURCE_COMPILER)]


def import_assets(files, workspace, kind, keys, pins=None):
    recipe = workspace / f"{kind}-input.json"
    recipe.write_bytes(canonical({name: sorted(keys) if name == kind else [] for name in BUILD_STAGES}))
    expected_type = BUILD_STAGES[kind]
    received = {}
    with (workspace / f"{kind}.sourceir").open("xb") as payload, (workspace / f"{kind}.jsonl").open("xb") as index:
        with (workspace / f"{kind}-import-errors.txt").open("w+b") as errors:
            with subprocess.Popen([*source_importer(), "world-united-assets", str(recipe)], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=errors,
                                  creationflags=subprocess.CREATE_NO_WINDOW) as worker:
                try:
                    for path in files:
                        if not 8 <= path.stat().st_size <= MEMBER_CAP:
                            raise ValueError(f"Invalid World United member size: {path.name}")
                        data = path.read_bytes()
                        worker.stdin.write(struct.pack("<I", len(data)))
                        worker.stdin.write(data)
                        worker.stdin.flush()
                        while (record_type := struct.unpack("<I", receive(worker.stdout, 4))[0]) != 0:
                            key, meta_size, size = struct.unpack("<III", receive(worker.stdout, 12))
                            key = f"{key:08x}"
                            if record_type != expected_type or key not in keys or not 0 < size <= RECORD_CAP or not 0 < meta_size <= 65536:
                                raise ValueError("Invalid World United asset record.")
                            metadata = json.loads(receive(worker.stdout, meta_size))
                            entry = receive(worker.stdout, size)
                            if key in received:
                                continue
                            checksum = sha256(entry).hexdigest()
                            if pins is not None:
                                member, expected = pins[key]
                                if path.name.lower() != Path(member).name.lower() or checksum != expected:
                                    continue
                            payload.write(bytes((-payload.tell()) % 64))
                            index.write(canonical({"key": key, "offset": payload.tell(), "bytes": size,
                                                   "sha256": checksum, "metadata": metadata}) + b"\n")
                            payload.write(entry)
                            if kind == "models":
                                received[key] = {f"{part['diffuse']:08x}" for part in model(entry)["materials"]}
                            else:
                                received[key] = None
                    worker.stdin.write(bytes(4))
                    worker.stdin.flush()
                    if worker.wait(timeout=20) != 0:
                        raise ValueError("The World United asset importer failed.")
                except BaseException as error:
                    if worker.poll() is None:
                        worker.kill()
                    worker.wait()
                    if isinstance(error, (BrokenPipeError, ValueError)):
                        errors.seek(0)
                        detail = errors.read(4096).decode("utf-8", errors="replace").strip()
                        if detail:
                            raise ValueError(f"World United {kind}の読み込みに失敗しました。 {detail}") from error
                    raise
    if pins is not None and received.keys() != keys:
        raise ValueError(f"World United original {kind} differ from the saved scenery: "
                         f"{', '.join(sorted(keys - received.keys())[:8])}")
    return received


def geometry_inputs(files, workspace, scope=None, asset_pins=None):
    members = sorted(path for name, path in files.items()
                     if name.startswith("tracks/") and name != "tracks/streaml5ra_25000.bun")
    scenery = []
    keys = set()
    for path in members:
        data = path.read_bytes()
        targets = tuple(matching_sections(data))
        if targets:
            scenery.append((path.name.lower(), data, targets))
        for section, infos, instances in sections(data):
            for region, wanted in targets:
                if wanted == section:
                    keys.update(key for _, lods, _, _ in placements(infos, instances, region) for key in lods)
    if not scenery or not keys:
        raise ValueError("No supported World United scenery was found in the selected originals.")
    if asset_pins is None:
        models = import_assets(members, workspace, "models", keys)
    else:
        models = import_assets(members, workspace, "models", set(asset_pins["models"]), asset_pins["models"])
    if not models:
        raise ValueError("No World United models could be decoded from the selected originals.")
    if asset_pins is None:
        import_assets(members, workspace, "textures", set().union(*models.values()) - {"00000000"})
    else:
        import_assets(members, workspace, "textures", set(asset_pins["textures"]), asset_pins["textures"])
    if scope is None:
        return scenery
    available = {track: (payload, set(targets)) for track, payload, targets in scenery}
    ordered = []
    for track, region, section in scope:
        match = available.get(Path(track).name.lower())
        if match is None or (region, section) not in match[1]:
            raise ValueError(f"The saved United source section is absent: {track}/{section}")
        ordered.append((track, match[0], [(region, section)]))
    return ordered


def dock_united(files, package, build, output, city, *, progress, preserve_original_collision=False):
    from compile_world_united_mesh import SECTION_START

    work = output.parent / "united-source"
    work.mkdir()
    base_world = package / "World"
    city_manifest = json.loads((city / "mount.json").read_bytes()) if city else None
    master_path = (city / "L2RA.BUN") if city else package / "Core/TRACKS/L2RA.BUN"
    original_master = files["tracks/l5ra.bun"]
    selection = load_edge_selection(LOCATION / "united-road-selection.json")
    roads, report = compose(master_path.read_bytes(), None, original_master.read_bytes(),
                            tuple(REGIONS), True, source_edges=selection)
    if (report["sourceEdgesWithNativeJunctionConflict"] or any(
            row["appendedNativeEdges"] + row["alreadyInNativeGraph"] != row["sourceEdges"]
            for row in report["regionalCoverage"].values())):
        raise ValueError("Some of the supported World United roads could not be connected.")
    progress("World Unitedのメッシュと材質を生成", 91)
    saved = united_recipe()
    with closing(Reader(base_world)) as base:
        quality = json.loads(base.read(1, "world-definition"))["quality"].casefold()
    track_members = geometry_inputs(files, work, scope=saved["sections"], asset_pins=saved["assets"])
    source_manifest = {"files": {name: digest(path) for name, path in files.items()}}
    geometry = trial_build(base_world, build / "source", build / "models", work, track_members, output,
                           source_manifest=source_manifest, max_output_bytes=512 * 1024**2)
    if sum(row["pages"] for row in geometry["regions"].values()) != len(saved["sections"]):
        raise ValueError("World Unitedの生成区画が保存済みの区画一覧と一致しません。")
    baker = (LOCATION / "bin/BakeRc7Geometry.exe" if getattr(sys, "frozen", False)
             else PROJECT / "evidence/rc7-20261202/BakeRc7Geometry.exe")
    edits = saved["geometry"] if quality == "x360" else saved["geometryNormalWorld"]
    baked = bake_saved_scenery(output / "World", "WorldUnited", edits, work,
                              baker=baker, repacker=REPACKER)
    edited = work / "edited-world"
    weather, weather_source = weather_records(original_master)
    definition = {"authoredWeatherSourceSha256": weather_source}
    extra = {(51, "environment/weather-zones"): weather}
    if city:
        from rc7_native_world import PROJECT_SHA, RECIPES
        appearance = json.loads((RECIPES / "united-appearance.json").read_bytes())
        definition["authoredProjectSha256"] = PROJECT_SHA
        extra[51, "environment/united-appearance"] = canonical(
            {**appearance, "schema": 2, "authoredProjectSha256": PROJECT_SHA})
    geometry.update(write_edited_world(output / "World", baked, edited, digest(UNITED_RECIPE),
                                       definition_changes=definition, additions=extra))
    (output / "World").rename(work / "original-world")
    edited.rename(output / "World")
    (output / "geometry-receipt.json").write_bytes(canonical(geometry))
    with closing(Reader(base_world)) as base:
        calibration = json.loads(base.read(71, "world-and-radar-calibration"))
    with closing(Reader(output / "World")) as reader:
        if not any(asset["kind"] == 21 for asset in reader.assets.values()):
            raise ValueError(f"No World United terrain was produced for section {SECTION_START}.")
    route = []
    atlas = package / "Native/original-map-textures.bin"
    if city:
        from rc7_bridge_map import read_trace

        route = physics_axes(read_trace()[0]).tolist()
        atlas = city / "map-textures.bin"
    progress("World Unitedの当たり判定と地図を生成", 93)
    map_payload, _ = prepare(files["Media/map_textures/worldmap_texture_mapgadget.png"].read_bytes(),
                             atlas.read_bytes(), calibration, route)
    (output / "map-textures.bin").write_bytes(map_payload)
    surfaces = json.loads((LOCATION / "rc7-surface-names.json").read_bytes())
    collision = compile_addon(files["tracks/streaml5ra_25000.bun"], base_world,
                              surfaces["mw"], surfaces["carbon"], output / "collision.wmc")
    if not preserve_original_collision:
        collision.update(repair_united_palmont(output / "collision.wmc"))
    if city:
        master_path.write_bytes(roads)
        city_manifest["roadMasterSha256"] = sha256(roads).hexdigest()
        (city / "mount.json").write_bytes(canonical(city_manifest))
    else:
        (output / "L2RA.BUN").write_bytes(roads)
    mount = {"schema": 1, "buildId": geometry["buildId"], "baseBuildId": geometry["baseBuildId"],
             "cityBuildId": city_manifest["buildId"] if city_manifest else "",
             "indexSha256": geometry["indexSha256"], "collisionSha256": collision["collisionSha256"],
             "roadMasterSha256": sha256(roads).hexdigest(), "mapSha256": sha256(map_payload).hexdigest()}
    (output / "mount.json").write_bytes(canonical(mount))
    return output
