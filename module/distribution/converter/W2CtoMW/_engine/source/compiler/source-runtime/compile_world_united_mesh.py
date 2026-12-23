"""Build isolated trial terrain pages from local United streams and W2C IR."""

from collections import Counter, defaultdict
from hashlib import file_digest, sha256
import json
from pathlib import Path
import struct
import subprocess

from bundle import Reader, Slice, Writer, canonical, compiler_source_digest
from model_gpu import compile_all
from source_ir import Container, scene
from terrain_compile import GPU, write_cpu
from tri_city_bay import NoLights, REPACKER, dds
from world_united_scenery import bake, placements, resolve, sections


SECTION_START = 28000
SECTION_LIMIT = 32000


def digest(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def state_rows(bank):
    if bank[:8] != b"W2MATB1\0" or struct.unpack_from("<I", bank, 20)[0] != 88:
        raise ValueError("W2C effective material bank contract")
    count, = struct.unpack_from("<I", bank, 12)
    return {struct.unpack_from("<I", bank, offset)[0]: bank[offset:offset + 88]
            for offset in range(128, 128 + 88 * count, 88)}


def source_material(key, meta):
    state = (meta["AlphaUsageType"], meta["AlphaBlendType"], meta["RenderFlags"], meta["TilableUV"])
    env = struct.pack("<8iI4f3i", meta["ScrollType"], meta["ScrollTimeStep"],
                      meta["ScrollSpeedS"], meta["ScrollSpeedT"], meta["OffsetS"], meta["OffsetT"],
                      meta["ScaleS"], meta["ScaleT"], 0, 1., 1., 1., 0., 0, 0, 0)
    return struct.pack("<I4I", key, *state) + env + bytes(4)


class Models:
    def __init__(self, united, base):
        self.united, self.base = GPU(united), GPU(base)
        self.available = set(self.united.rows) | set(self.base.rows)
        self.bounds = {key: row["metadata"]["bounds"] for bank in (self.base, self.united)
                       for key, row in bank.rows.items()}

    def get(self, key):
        return (self.united if key in self.united.rows else self.base).get(key)

    def close(self):
        for gpu in (self.united, self.base):
            gpu.cache.clear()
            gpu.data.close()
            gpu.file.close()


def base_placements(root):
    result = set()
    bank = Container(root, "scenes")
    try:
        for key in bank.entries:
            entry = scene(bank.get(key))
            for _, lods, transform, _ in placements(entry["infos"], entry["instances"]):
                result.update((lod, transform) for lod in lods)
            del entry
    finally:
        bank.close()
    return result


def trial_build(base_world, base_source, base_gpu, input_ir, track_members, output,
                *, source_manifest, max_output_bytes):
    output.mkdir(exist_ok=False)
    work = output / "compiler"
    work.mkdir()
    gpu_path = work / "gpu"
    compile_all(input_ir, gpu_path)
    models = Models(gpu_path, base_gpu)
    texture_bank = Container(input_ir, "textures")
    base = Reader(base_world)
    try:
        material_rows = state_rows(base.read(11, "effective-materials"))
        used_base_materials = {h for h in material_rows if base.contains(32, f"textures/{h:08x}")}
        extra = {}
        for key, entry in texture_bank.entries.items():
            h = int(key, 16)
            if h in material_rows:
                continue
            raw = texture_bank.get(key)
            size = dds(raw, entry["metadata"])
            extra[h] = bytes(raw[:size])
            del raw
            material_rows[h] = source_material(h, entry["metadata"])
        header = bytearray(128)
        header[:8] = b"W2MATB1\0"
        struct.pack_into("<8I", header, 8, 1, len(material_rows), 0, 88, 0, 0, 1, 3)
        struct.pack_into("<3f", header, 76, 1, 1, 1)
        bank = bytes(header) + b"".join(material_rows[k] for k in sorted(material_rows))
        bank_path = work / "materials.bank"
        bank_path.write_bytes(bank)
        states = {key: struct.unpack_from("<4I", raw, 4) for key, raw in material_rows.items()}
        existing = base_placements(base_source)
        occupied = set()
        reports = defaultdict(Counter)
        missing_geometry = defaultdict(Counter)
        missing_textures = defaultdict(Counter)
        used_addon_textures = set()
        world = dict(runtime="WorldUnited", world="L5RA", gameNativeClosureComplete=False,
                     runtimeTrialReady=True, baseBuildId=base.build.hex(), sectionOffset=SECTION_START)
        scripts = (Path(__file__), Path(__file__).with_name("world_united_scenery.py"))
        compiler = sha256(canonical({**{path.name: compiler_source_digest(path) for path in scripts},
                                     REPACKER.name: digest(REPACKER)})).hexdigest()
        writer = Writer(output / "World", source_manifest, compiler, world)
        next_page = SECTION_START
        total_bytes = len(bank)
        try:
            writer.add(1, "world-definition", canonical(world), role=3)
            writer.add(11, "effective-materials", bank, role=3)
            for track, source, targets in track_members:
                for sid, infos, raw in sections(source):
                    for region, wanted in sorted(targets):
                        if sid != wanted:
                            continue
                        resolved, missing, counts = resolve(placements(infos, raw, region),
                                                            set() if region == "island" else existing,
                                                            models.available, occupied, models.bounds)
                        reports[region].update(counts)
                        missing_geometry[region].update(missing)
                        pieces, absent = bake(models, resolved, used_base_materials | extra.keys())
                        missing_textures[region].update(absent)
                        if not pieces:
                            continue
                        if next_page >= SECTION_LIMIT:
                            raise ValueError("World United section allocation exhausted")
                        cpu, packed = work / "section.cpu", work / "section.w2p"
                        meta = write_cpu(cpu, next_page, pieces, states, NoLights())
                        if meta is None or cpu.stat().st_size > 56 * 1024**2:
                            raise ValueError(f"Section needs subdivision: {region}:{sid}")
                        result = subprocess.run([str(REPACKER), str(cpu), str(bank_path), str(packed), "--lz4"],
                                                check=True, capture_output=True, text=True, timeout=60,
                                                creationflags=subprocess.CREATE_NO_WINDOW)
                        meta.update(json.loads(result.stdout))
                        total_bytes += packed.stat().st_size
                        if total_bytes > max_output_bytes:
                            raise ValueError("Packed terrain exceeds the trial's storage allocation")
                        used_addon_textures.update(set(meta["textures"]) & extra.keys())
                        meta.update(sourceRegion=region, sourceTrack=track, originalSceneSection=sid)
                        writer.add(21, f"section/{next_page}", Slice(packed, 0, packed.stat().st_size),
                                   meta, count=meta["clusters"], stride=40, dependencies=[(3, 11, "effective-materials")])
                        reports[region]["pages"] += 1
                        reports[region]["triangles"] += meta["sourceIndexCount"] // 3
                        next_page += 1
                        packed.unlink()
                        cpu.unlink()
            if next_page == SECTION_START or not used_addon_textures:
                raise ValueError("World United terrain or its original texture bank is empty.")
            for h in sorted(used_addon_textures):
                writer.add(32, f"texture/{h:08x}", extra[h], dict(sourceTextureHash=f"{h:08x}", variant=False))
            build = writer.finish()["buildId"]
        finally:
            writer.close()
        receipt = dict(buildId=build, baseBuildId=base.build.hex(),
                       indexSha256=digest(output / "World/L5RA.w2i"), materialSha256=sha256(bank).hexdigest(),
                       packedBytes=total_bytes, regions={r: dict(n) for r, n in reports.items()},
                       missingModels={r: [{"name": name, "lods": lods, "placements": n}
                                          for (name, lods), n in rows.most_common()]
                                      for r, rows in missing_geometry.items()},
                       missingTextureTriangles={r: {f"{h:08x}": n for h, n in rows.items()}
                                                for r, rows in missing_textures.items()})
        check = Reader(output / "World")
        try:
            for identity in check.assets:
                check.read_id(identity)
        finally:
            check.close()
        (output / "geometry-receipt.json").write_text(json.dumps(receipt, indent=2), encoding="utf-8")
        return receipt
    finally:
        base.close()
        texture_bank.close()
        models.close()
        for path in (work / "section.cpu", work / "section.w2p", work / "materials.bank",
                     gpu_path / "models.gpu", gpu_path / "models.gpu.jsonl", gpu_path / "compile-summary.json"):
            path.unlink(missing_ok=True)
        gpu_path.rmdir()
        work.rmdir()
