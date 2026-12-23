"""Build the authored ocean footprint from the locally generated sea faces."""

import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image, ImageDraw

from bundle import canonical
from rc7_bridge_scenery import draw_rows


RECIPES = Path(__file__).with_name("rc7-native")
SEA_MATERIAL = 0x89AA62AC
SIZE = 4096


def regions_config(generation, *, city=True, recipes=RECIPES):
    config = json.loads((recipes / "ocean-regions.json").read_bytes())
    config["mapId"] = generation
    if not city:
        config["regions"] = []
    return canonical(config)


def bake_coverage(world, baked, recipes=RECIPES):
    config = json.loads(regions_config(world.build.hex(), recipes=recipes))
    bounds = config["regions"][0]["bounds"]
    low, high = np.asarray(bounds, dtype=float).reshape(2, 2)
    scale = SIZE / (high - low)
    image = Image.new("L", (SIZE, SIZE))
    draw = ImageDraw.Draw(image)
    count = 0
    for asset in world.assets.values():
        if asset["kind"] != 21:
            continue
        info = asset["metadata"]
        section = info["sourceSection"]
        box = info["bounds"]
        if section == 26000 or box[2] > .04 or box[5] < -.55:
            continue
        replacement = baked / f"section-{section}.w2p" if baked is not None else None
        page = (replacement.read_bytes() if replacement is not None and replacement.is_file()
                else world.read(21, info["sourceKey"]))
        draw_count, = struct.unpack_from("<I", page, 32)
        draw_table, = struct.unpack_from("<Q", page, 64)
        materials = np.ndarray(draw_count, "<u4", page, draw_table + 4, (128,))
        if SEA_MATERIAL not in materials:
            continue
        for material, _, _, _, faces in draw_rows(page):
            if material != SEA_MATERIAL:
                continue
            points = faces["p"]
            water = points[((points[..., 2] >= -.55) & (points[..., 2] <= .04)).all(axis=1)]
            for face in (water[..., :2] - low) * scale:
                draw.polygon([tuple(vertex) for vertex in face], fill=255)
                count += 1
    if not count or image.getextrema() != (0, 255):
        raise ValueError("The generated ocean coverage is empty or covers all land")
    # The runtime rasterizes the separately bound authored exclusion polygons
    # conservatively into this footprint before sampling any water.
    return struct.pack("<8sII4f", b"W2OCOV1\0", SIZE, SIZE, *bounds) + image.tobytes()
