"""Rebuild saved connector scenery from local faces and authored structures."""

from contextlib import ExitStack, closing
from hashlib import sha256
import json
import struct
import zlib

import numpy as np

from bundle import Reader, canonical
from rc7_bridge_scenery import VERTEX, draw_rows, write_page
from rc7_saved_scenery import source_page_identity


def read_connector_recipe(directory, prefix="connector"):
    plan = json.loads(zlib.decompress((directory / f"{prefix}-scenery.json.z").read_bytes()))
    authored = zlib.decompress((directory / f"{prefix}-authored.bin.z").read_bytes())
    if plan["schema"] != 1 or sha256(authored).hexdigest() != plan["authoredSha256"]:
        raise ValueError("連絡路の編集データを照合できませんでした。")
    return plan["pages"], np.frombuffer(authored, VERTEX).reshape(-1, 3)


def relocated_faces(donor, rows, basis, offset):
    faces = np.asarray([donor[draw][ordinal] for draw, ordinal, _ in rows], dtype=VERTEX)
    points = faces["p"].copy()
    basis = np.asarray(basis, dtype="<f4")
    offset = np.asarray(offset, dtype="<f4")
    points[:, :, :2] = (points[:, :, :1] * basis[0] + points[:, :, 1:2] * basis[1] + offset)
    steps = np.asarray([steps for _, _, steps in rows], dtype="<i4")
    faces["p"] = (points.view("<u4") + steps.view("<u4")).view("<f4")
    return faces


def model_faces(payload):
    """Read the locally compiled model vertices and triangles used by placements."""
    if payload[:8] != b"W2SGPU1\0" or struct.unpack_from("<I", payload, 28)[0] != 40:
        raise ValueError("連絡路の配置モデルを読み込めませんでした。")
    material_count, clusters = struct.unpack_from("<2I", payload, 20)
    table, start = struct.unpack_from("<2Q", payload, 64)
    textures = [struct.unpack_from("<I", payload, table + 96 * i + 16)[0] for i in range(material_count)]
    for cluster in range(clusters):
        _, material, count, n, vertex, index = struct.unpack_from("<4I2Q", payload, start + 96 * cluster)
        vertices = np.frombuffer(payload, VERTEX, count=count, offset=vertex)
        topology = np.frombuffer(payload, "<u2", count=n, offset=index).reshape(-1, 3)
        yield textures[material], vertices[topology]


def place_fixture(face, basis, offset, *, keep_sun=False):
    basis = np.asarray(basis, dtype="<f8")
    position = face["p"].astype("<f8") @ basis + offset
    normal = face["normal"].astype("<f8") @ basis
    magnitude = np.linalg.norm(normal, axis=1, keepdims=True)
    normal /= np.maximum(magnitude, np.finfo("<f8").tiny)
    placed = face.copy()
    placed["p"] = position
    placed["normal"] = normal
    if not keep_sun:
        placed["sun"] = 1
    return placed


def fixture_faces(records, read_model):
    models = {}
    faces = []
    for primary, asset, expected, cluster, ordinal, order, basis, offset, rounding, *lighting in records:
        key = (primary, asset)
        if key not in models:
            payload = read_model(primary, asset)
            if sha256(payload).hexdigest() != expected:
                raise ValueError(f"連絡路の配置モデルが対応原本と一致しません。 {asset}")
            models[key] = list(model_faces(payload))
        local = models[key][cluster][1][ordinal][order]
        placed = place_fixture(local, basis, offset)
        if lighting:
            channel_shifts = np.arange(0, 32, 8, dtype="<u4")
            channels = ((placed["color"][:, None] >> channel_shifts) & 255).astype("<i2")
            channels += np.asarray(lighting[0], dtype="<i2")
            if np.any((channels < 0) | (channels > 255)):
                raise ValueError("連絡路の頂点照明が範囲外です。")
            placed["color"] = np.bitwise_or.reduce(channels.astype("<u4") << channel_shifts, axis=1)
        faces.append(apply_rounding(placed, rounding))
    return np.asarray(faces, dtype=VERTEX)


def apply_rounding(face, rounding):
    for field, steps in rounding.items():
        value = face[field].copy().view("<u4")
        face[field] = (value + np.asarray(steps, "<i4").view("<u4")).view("<f4")
    return face


def clip_earthwork(original, weights):
    weights = np.asarray(weights, "<f8")
    face = original.copy()
    for field in ("p", "normal", "uv"):
        face[field] = weights @ original[field]
    normals = face["normal"].astype("<f8")
    face["normal"] = normals / np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), np.finfo("<f8").tiny)
    channels = (original["color"][:, None] >> np.arange(0, 32, 8, dtype="<u4")) & 255
    channels = np.clip(np.rint(weights @ channels), 0, 255).astype("<u4")
    face["color"] = np.bitwise_or.reduce(channels << np.arange(0, 32, 8, dtype="<u4"), axis=1)
    face["sun"] = 1
    return face


def shoreline_faces(inventory, read_source):
    sources = {}
    for section, expected in inventory["sources"].items():
        page = read_source(int(section))
        if source_page_identity(page) != expected:
            raise ValueError(f"海岸の移設元が対応原本と一致しません。 セクション {section}")
        sources[int(section)] = list(draw_rows(page))
    faces = []
    for section, draw, ordinal, basis, offset, rounding, *vertices in inventory["faces"]:
        rows = sources[section]
        original = (np.asarray([rows[d][4][f, v] for d, f, v in vertices[0]], dtype=VERTEX)
                    if vertices else rows[draw][4][ordinal])
        if basis is None:
            faces.append(original)
        else:
            moved = place_fixture(original, basis, offset, keep_sun=True)
            faces.append(apply_rounding(moved, rounding))
    return np.asarray(faces, dtype=VERTEX)


def replay_connector(page, bank, plan, authored, output, repacker, section, *,
                     read_source=None, read_model=None, read_city=None):
    source = source_page_identity(page)
    if source not in plan["sources"]:
        raise ValueError(f"連絡路の編集元が対応原本と一致しません。 セクション {section}")
    original = [draw[4] for draw in draw_rows(page)]
    relocated = []
    for move in plan.get("relocations", {}).get(source, ()):
        donor = read_source(move["section"])
        if source_page_identity(donor) != move["source"]:
            raise ValueError(f"連絡路の移設元が対応原本と一致しません。 セクション {move['section']}")
        relocated.append(relocated_faces([row[4] for row in draw_rows(donor)], move["faces"],
                                         move["basis"], move["offset"]))
    if plan.get("fixtures"):
        relocated.append(fixture_faces(plan["fixtures"], read_model))
    if earthwork := plan.get("earthwork"):
        donor = read_city(earthwork["section"])
        if source_page_identity(donor) != earthwork["source"]:
            raise ValueError("連絡路の取付部に必要な地形が対応原本と一致しません。")
        terrain = [row[4] for row in draw_rows(donor)]
        faces = [apply_rounding(clip_earthwork(terrain[draw][ordinal], weights), rounding)
                 for draw, ordinal, weights, rounding in earthwork["faces"]]
        relocated.append(np.asarray(faces, dtype=VERTEX))
    if shoreline := plan.get("shoreline", {}).get(source):
        relocated.append(shoreline_faces(shoreline, read_source))
    draws, bounds = [], []
    for material, owner, order, lights, box, spans in plan["sources"][source]:
        rows = []
        for draw, start, count in spans:
            if draw < -1:
                triangles = relocated[-draw - 2]
            else:
                triangles = authored if draw == -1 else original[draw]
            if start < 0 or count < 1 or start + count > len(triangles):
                raise ValueError(f"連絡路の面指定が範囲外です。 セクション {section}")
            rows.append(triangles[start:start + count])
        draws.append((material, owner, order, bytes.fromhex(lights), np.concatenate(rows)))
        bounds.append(box)
    packed = write_page(draws, bounds, bank, output, repacker, section=section)
    if source_page_identity(packed) != plan["target"]:
        raise ValueError(f"連絡路の配置が保存済みの編集と一致しません。 セクション {section}")
    return {"section": section, "original": sha256(page).hexdigest(),
            "triangles": sum(len(row[4]) for row in draws), "draws": len(draws),
            "sha256": sha256(packed).hexdigest()}


def bake_rockport_connector(world, recipes, baked, repacker, *, city=None, united=False):
    plans, authored = read_connector_recipe(recipes, "connector-base")
    if united:
        path = recipes / "stadium-portal.json.z"
        plans["3686"] = json.loads(zlib.decompress(path.read_bytes()))
    manifest = baked / "geometry.json"
    rows = {row["section"]: row for row in json.loads(manifest.read_bytes())}
    with ExitStack() as stack:
        local = stack.enter_context(closing(Reader(world)))
        bay = stack.enter_context(closing(Reader(city))) if city else None
        bank = local.read(11, "effective-materials")

        def read_source(section):
            return local.read(21, f"section/{section}")

        def read_model(primary, asset):
            return (local if primary else bay).read(22, asset)

        def read_city(section):
            return bay.read(21, f"section/{section}")

        for key, plan in plans.items():
            section = int(key)
            destination = baked / f"section-{section}.w2p"
            pending = destination.with_name(f"section-{section}.pending.w2p")
            rows[section] = replay_connector(read_source(section), bank, plan, authored,
                                             pending, repacker, section, read_source=read_source,
                                             read_model=read_model, read_city=read_city)
            pending.replace(destination)
    manifest.write_bytes(canonical(list(rows.values())))
