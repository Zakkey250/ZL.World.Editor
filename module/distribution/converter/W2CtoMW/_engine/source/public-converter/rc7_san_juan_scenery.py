"""Rebuild the authored approach and original intersection signals."""

from contextlib import closing
import json
import struct
import zlib

import numpy as np

from bundle import Reader, canonical
from rc7_bridge_scenery import VERTEX, draw_bounds, draw_rows, write_page
from rc7_connector_scenery import read_connector_recipe, replay_connector
from rc7_layout import digest


SECTION = 1092
SIGNALS = {
    0x5FA9D9B5: (((-4325.6, 1913.5, 134.2), 336), ((-4325.6, 1921.7, 128.9), 168)),
    0x41C44F0B: (((-4326.23, 1921.67, 130.58), 44), ((-4326.09, 1915.95, 134.90), 18)),
}


def original_signals(original, material, parts):
    for target, triangle_count in parts:
        matches = [row for row in original if row[0] == material and len(row[4]) == triangle_count
                   and np.linalg.norm((row[5][:3] + row[5][3:]) / 2 - target) < .25]
        if len(matches) != 1:
            raise ValueError("The original San Juan intersection signal does not match its source")
        yield matches[0]


def page_rows(page):
    return [(*draw, np.asarray(box)) for draw, box in zip(draw_rows(page), draw_bounds(page), strict=True)]


def bake_entrance(source, recipes, baked, repacker):
    authored = json.loads(zlib.decompress((recipes / "san-juan-entrance.json.z").read_bytes()))
    path = baked / f"section-{SECTION}.w2p"
    manifest = baked / "geometry.json"
    records = json.loads(manifest.read_bytes())
    receipt = next(row for row in records if row["section"] == SECTION)
    rows = page_rows(path.read_bytes())
    with closing(Reader(source)) as world:
        bank = world.read(11, "effective-materials")
        original = page_rows(world.read(21, f"section/{SECTION}"))
        approach, models = read_connector_recipe(recipes, "san-juan-approach")

        def read_source(number):
            return world.read(21, f"section/{number}")

        for key, plan in approach.items():
            section = int(key)
            destination = baked / f"section-{section}.w2p"
            pending = destination.with_suffix(".new")
            rebuilt = replay_connector(read_source(section), bank, plan, models,
                                       pending, repacker, section, read_source=read_source)
            pending.replace(destination)
            records = [row for row in records if row["section"] != section]
            records.append(rebuilt)
    for material, vertices in authored["draws"]:
        raw = np.asarray(vertices, dtype="f8")
        if raw.ndim != 2 or raw.shape[1] != 9 or not np.isfinite(raw).all() or len(raw) % 3:
            raise ValueError("Invalid authored San Juan approach vertices")
        triangles = np.zeros(len(raw), dtype=VERTEX)
        triangles["p"], triangles["normal"] = raw[:, :3], raw[:, 3:6]
        triangles["uv"], triangles["color"], triangles["sun"] = raw[:, 6:8], raw[:, 8].astype("<u4"), 1
        box = np.concatenate((triangles["p"].min(0), triangles["p"].max(0)))
        rows.append((material, 0xFFFFFFFE, 0, b"\xff" * 64, triangles.reshape(-1, 3), box))
    known = {(material, face.tobytes()) for material, _, _, _, faces, _ in rows if material in SIGNALS
             for face in faces}
    for material, parts in SIGNALS.items():
        for row in original_signals(original, material, parts):
            expected = {(material, face.tobytes()) for face in row[4]}
            overlap = expected & known
            if overlap and overlap != expected:
                raise ValueError("An original San Juan intersection signal is partially present")
            if not overlap:
                rows.append(row)
    pending = path.with_suffix(".new")
    result = write_page([row[:5] for row in rows], [row[5] for row in rows], bank, pending, repacker, section=SECTION)
    pending.replace(path)
    indices, draws = struct.unpack_from("<2I", result, 28)
    receipt.update(triangles=indices // 3, draws=draws, sha256=digest(result))
    manifest.write_bytes(canonical(records))
