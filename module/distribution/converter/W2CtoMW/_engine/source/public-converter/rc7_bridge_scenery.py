"""Compose the authored Rainbow Bridge with scenery read from local W2C."""

from collections import defaultdict
from contextlib import closing
from hashlib import blake2b, sha256
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
import zlib

import lz4.block
import numpy as np

from bundle import Reader, canonical


SECTION = 1855
VERTEX = np.dtype([("p", "<f4", 3), ("normal", "<f4", 3), ("color", "<u4"),
                   ("uv", "<f4", 2), ("sun", "<f4")])
NO_SHADOW = {0x57FC91B7, 0xD2E09151, 0x29D9478C}


def draw_rows(page):
    if page[:8] != b"W2GPAGE2":
        raise ValueError("The local world contains an unsupported bridge scenery page")
    clusters, _, _, draws, _, spans = struct.unpack_from("<6I", page, 20)
    cluster_table, draw_table, span_table = struct.unpack_from("<3Q", page, 56)
    decoded = []
    for index in range(clusters):
        off, stored, size, vertices, indices, shadows, codec, crc, raw_crc = struct.unpack_from(
            "<3Q6I", page, cluster_table + index * 128)
        payload = page[off:off + stored]
        raw = lz4.block.decompress(payload, uncompressed_size=size) if codec == 1 else payload
        if (codec not in (0, 1) or zlib.crc32(payload) != crc or zlib.crc32(raw) != raw_crc
                or len(raw) != vertices * VERTEX.itemsize + (indices + shadows) * 2):
            raise ValueError("A local bridge cluster failed its integrity check")
        decoded.append((np.frombuffer(raw, VERTEX, vertices),
                        np.frombuffer(raw, "<u2", indices, vertices * VERTEX.itemsize)))
    parts = [[] for _ in range(draws)]
    for index in range(spans):
        draw, cluster, _, count, start = struct.unpack_from("<5I", page, span_table + index * 32)
        vertices, indices = decoded[cluster]
        parts[draw].append(vertices[indices[start:start + count]])
    for index, fragments in enumerate(parts):
        offset = draw_table + index * 128
        material, = struct.unpack_from("<I", page, offset + 4)
        owner, order = struct.unpack_from("<2I", page, offset + 112)
        yield material, owner, order, page[offset + 48:offset + 112], np.concatenate(fragments).reshape(-1, 3)


def face_key(face):
    return blake2b(face["p"].tobytes(), digest_size=16).hexdigest()


def draw_bounds(page):
    count, = struct.unpack_from("<I", page, 32)
    table, = struct.unpack_from("<Q", page, 64)
    return [struct.unpack_from("<6f", page, table + index * 128 + 24) for index in range(count)]


def write_page(draws, bounds, bank, path, repacker, *, section=SECTION):
    count, = struct.unpack_from("<I", bank, 12)
    default = struct.unpack_from("<2I", bank, 24)
    material_modes = {mat: (usage, blend) for mat, usage, blend in
                      (struct.unpack_from("<3I", bank, 128 + index * 88) for index in range(count))}
    meshes, lights, owners = bytearray(), bytearray(), bytearray()
    shadow_rows, passes = defaultdict(list), [[], []]
    vertices, indices = [], []
    cursor = 0
    for index, ((mat, owner, order, light, faces), box) in enumerate(zip(draws, bounds, strict=True)):
        positions = faces["p"]
        if not (np.all(positions >= box[:3]) and np.all(positions <= box[3:])):
            raise ValueError("The authored bridge streaming bounds do not cover local scenery")
        length = faces.size
        span = np.arange(cursor, cursor + length, dtype="<u4").tobytes()
        meshes.extend(struct.pack("<5I6f", mat, cursor, length, cursor, length, *box))
        vertices.append(faces.tobytes())
        indices.append(np.arange(length, dtype="<u4").tobytes())
        lights.extend(light)
        owners.extend(struct.pack("<I", owner))
        passes[order].append(index)
        usage, blend = material_modes.get(mat, default)
        if owner != 0xFFFFFFFF and mat not in NO_SHADOW and usage != 1 and blend == 0:
            shadow_rows[owner].append(span)
        cursor += length
    shadows, shadow_draws = bytearray(), bytearray()
    for owner, pieces in sorted(shadow_rows.items()):
        first = len(shadows) // 4
        shadows.extend(b"".join(pieces))
        shadow_draws.extend(struct.pack("<3I", owner, first, len(shadows) // 4 - first))
    bounds = np.asarray(bounds, dtype="<f4")
    header = bytearray(128)
    header[:8] = b"W2ORCL2\0"
    struct.pack_into("<12I6f", header, 8, 1, 128, section, cursor, cursor,
                     len(draws), len(draws), len(draws), len(shadows) // 4,
                     len(shadow_rows), len(passes[0]), len(passes[1]),
                     *bounds[:, :3].min(0), *bounds[:, 3:].max(0))
    with TemporaryDirectory(dir=path.parent, prefix=".rc7-bridge-") as folder:
        oracle = Path(folder) / "bridge.oracle"
        materials = Path(folder) / "materials.bank"
        materials.write_bytes(bank)
        with oracle.open("xb") as out:
            for block in (header, *vertices, *indices, meshes, lights, owners, shadows, shadow_draws,
                          *(np.asarray(order, dtype="<u4").tobytes() for order in passes)):
                out.write(block)
        call = subprocess.run([str(repacker), str(oracle), str(materials), str(path), "--lz4"],
                              capture_output=True, text=True,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if call.returncode:
            raise ValueError(f"レインボーブリッジを組み立てられませんでした。 {call.stderr.strip()}")
    payload = path.read_bytes()
    actual = list(draw_rows(payload))
    if len(actual) != len(draws) or any(a[:4] != b[:4] or a[4].tobytes() != b[4].tobytes()
                                        for a, b in zip(actual, draws, strict=True)):
        raise ValueError("Rainbow Bridge draw readback differs from the authored scene")
    return payload


def bake_bridge(world, recipes, baked, repacker):
    recipe = json.loads(zlib.decompress((recipes / "bridge-draws.json.z").read_bytes()))
    authored = zlib.decompress((recipes / "bridge-authored.bin.z").read_bytes())
    if sha256(authored).hexdigest() != recipe["authoredSha256"]:
        raise ValueError("The authored Rainbow Bridge resource differs from its recipe")
    need = defaultdict(set)
    for row in recipe["draws"]:
        if "source" in row:
            for section, position, fingerprint in row["source"]:
                need[section].add((row["material"], position, fingerprint))
    resolved = {}
    with closing(Reader(world)) as local:
        for section, keys in need.items():
            page = local.read(21, f"section/{section}")
            by_position = defaultdict(set)
            for mat, position, fingerprint in keys:
                by_position[mat, position].add(fingerprint)
            materials = {mat for mat, _, _ in keys}
            for mat, _, _, _, faces in draw_rows(page):
                if mat not in materials:
                    continue
                for face in faces:
                    position = face_key(face)
                    if (mat, position) in by_position:
                        fingerprint = blake2b(face.tobytes(), digest_size=16).hexdigest()
                        if fingerprint in by_position[mat, position]:
                            resolved[section, mat, position, fingerprint] = face
            if any((section, *key) not in resolved for key in keys):
                raise ValueError(f"レインボーブリッジの対岸景観が原本と一致しません。 セクション {section}")
        original = local.read(21, f"section/{SECTION}")
        bank = local.read(11, "effective-materials")
    draws = []
    for row in recipe["draws"]:
        mat = row["material"]
        if "source" in row:
            faces = np.asarray([resolved[section, mat, pos, fingerprint]
                                for section, pos, fingerprint in row["source"]], dtype=VERTEX)
        else:
            start, count = row["authored"]
            faces = np.frombuffer(authored, VERTEX, count * 3, start).reshape(-1, 3)
        draws.append((mat, row["owner"], row["pass"], bytes.fromhex(row["lights"]), faces))
    if sum(faces.shape[0] for _, _, _, _, faces in draws) != recipe["triangles"]:
        raise ValueError("Rainbow Bridge face count differs")
    bounds = [row["bounds"] for row in recipe["draws"]]
    packed = write_page(draws, bounds, bank, baked / f"section-{SECTION}.w2p", repacker)
    manifest = baked / "geometry.json"
    rows = json.loads(manifest.read_bytes())
    rows.append({"section": SECTION, "original": sha256(original).hexdigest(), "triangles": recipe["triangles"],
                 "draws": len(draws), "sha256": sha256(packed).hexdigest()})
    manifest.write_bytes(canonical(rows))


def replay_coastal_scenery(original, bridge, bank, plan, output, repacker, section):
    """Apply saved face selections to the local world and the rebuilt bridge."""
    from rc7_saved_scenery import source_page_identity

    pages = (original, bridge)
    if [source_page_identity(page) for page in pages] != plan["inputs"]:
        raise ValueError(f"海岸遠景の編集元が対応原本と一致しません。 セクション {section}")
    sources = [[row[4] for row in draw_rows(page)] for page in pages]
    draws, bounds = [], []
    for material, owner, order, lights, box, spans, normal_steps in plan["draws"]:
        pieces = []
        for source, draw, first, count in spans:
            pieces.append(sources[source][draw][first:first + count])
        faces = np.concatenate(pieces)
        for index, steps in normal_steps:
            # The saved bridge copies differ in float rounding after normalization.
            normals = faces["normal"][index].copy()
            faces["normal"][index] = (normals.view("<u4") + np.asarray(steps, dtype="<u4")).view("<f4")
        draws.append((material, owner, order, bytes.fromhex(lights), faces))
        bounds.append(box)
    packed = write_page(draws, bounds, bank, output, repacker, section=section)
    if source_page_identity(packed) != plan["result"]:
        raise ValueError(f"海岸遠景を保存済みの配置に復元できませんでした。 セクション {section}")
    return {"section": section, "original": sha256(original).hexdigest(),
            "triangles": sum(len(row[4]) for row in draws), "draws": len(draws),
            "sha256": sha256(packed).hexdigest()}


def bake_coastal_scenery(world, edition, recipes, baked, repacker):
    recipe = json.loads(zlib.decompress((recipes / "coastal-scenery.json.z").read_bytes()))
    manifest = baked / "geometry.json"
    rows = {row["section"]: row for row in json.loads(manifest.read_bytes())}
    bridge = (baked / f"section-{SECTION}.w2p").read_bytes()
    with closing(Reader(world)) as local:
        bank = local.read(11, "effective-materials")
        for key, plan in recipe[edition].items():
            section = int(key)
            original = local.read(21, f"section/{section}")
            output = baked / f"section-{section}.w2p"
            pending = output.with_suffix(".new")
            rows[section] = replay_coastal_scenery(original, bridge, bank, plan, pending, repacker, section)
            pending.replace(output)
    manifest.write_bytes(canonical(list(rows.values())))
