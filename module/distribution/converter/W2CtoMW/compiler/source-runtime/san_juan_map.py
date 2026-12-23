"""Move the locally supplied United island art onto the authored San Juan roads."""

import argparse
from hashlib import sha256
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy.spatial import cKDTree

from tri_city_connection import read_graph, render_axes
from tri_city_map import SIZE, SPAN, SHIFT, encode
from world_united_map import BLOCKS, TILE, decode, radar_offset, read_radar, tile_banks


SOURCE_MAP = "4bb9c29ec588c0557aea77c7824e2dca53c12e1c816a50c5a9fc4fc184def3e3"
BOX = (455, 655, 650, 790)
ISLAND_OUTLINE = ((483, 693), (514, 681), (594, 683), (627, 691), (644, 714),
                  (642, 754), (621, 773), (485, 777), (465, 753), (462, 718))
SOURCE_CENTER = np.array([-8189.05516492, -2526.03069195])
SOURCE_SCALE = np.array([[.1077835741, .0003531857], [-.0003531857, .1077835741]])
SOURCE_ORIGIN = np.array([557.50425095, 722.21150277])
DISTRICT_ROTATION = np.array([[.6282754, -.777991], [.777991, .6282754]])
DISTRICT_OFFSET = np.array([-1072.458, -5185.4297])


def projection(calibration):
    sx, ox, sy, oy = calibration["parameters"]
    zoom = SIZE / SPAN
    return np.array([sx, -sy]) * zoom, np.array([6016 * sx + ox + SHIFT[0], 546 * sy + oy + SHIFT[1]]) * zoom


def relation(to_pixel, origin):
    linear = np.diag(1 / to_pixel) @ DISTRICT_ROTATION.T @ np.diag([1, -1]) @ SOURCE_SCALE
    offset = ((-origin / to_pixel - DISTRICT_OFFSET) @ DISTRICT_ROTATION.T * [1, -1] - SOURCE_CENTER) @ SOURCE_SCALE
    offset += SOURCE_ORIGIN - BOX[:2]
    return (*linear[:, 0], offset[0], *linear[:, 1], offset[1])


def junction_edges(layout, author, to_pixel, origin):
    raw, edges, _ = read_graph(layout)
    positions = render_axes(raw)
    moved = np.asarray([row[1:] for row in author["moved"]])
    if len(moved) != 187:
        raise ValueError("The San Juan CARP edit list differs")
    distances, _ = cKDTree(moved).query(positions)
    matching = distances < 1
    connectors = edges[matching[edges].sum(1) == 1]
    if len(connectors) != 3 or len(set(connectors[~matching[connectors]])) != 1:
        raise ValueError("The San Juan junction differs from the authored CARP connections")
    junction = int(connectors[~matching[connectors]][0])
    # Extend the drawn lines through the modelled approach until the next
    # original network junction. Other regional CARP edges retain their art.
    extra = []
    node, previous = junction, None
    for _ in range(8):
        adjacent = edges[(edges == node).any(1)]
        candidates = [int(b if a == node else a) for a, b in adjacent
                      if not matching[b if a == node else a] and (b if a == node else a) != previous]
        if len(candidates) != 1 or np.linalg.norm(positions[candidates[0], :2] - positions[junction, :2]) > 425:
            break
        target, = candidates
        extra.append((node, target))
        if len(adjacent) > 2 and node != junction:
            break
        previous, node = node, target
    connections = np.concatenate((connectors, np.asarray(extra, dtype=connectors.dtype).reshape((-1, 2))))
    district = edges[(matching[edges]).all(axis=1)]
    if not len(district):
        raise ValueError("The San Juan district road graph is empty")
    return positions[connections, :2] * to_pixel + origin, positions[district, :2] * to_pixel + origin


def atlas_layer(source, destination, affine, roads, clear_old):
    old = Image.new("L", (SIZE, SIZE))
    art_mask = old
    image = destination
    if source is not None:
        mask = Image.new("L", (SIZE, SIZE))
        ImageDraw.Draw(mask).polygon(ISLAND_OUTLINE, fill=255)
        box_mask = np.asarray(mask.crop(BOX), dtype=float) / 255
        rgba = np.asarray(source.crop(BOX).convert("RGBA")).copy()
        blue = rgba[:, :, 2].astype(float) - rgba[:, :, 0]
        alpha = np.clip((blue - 14) * 3.3, 0, 255) * box_mask
        rgba[:, :, 3] = alpha.astype("u1")
        art = Image.fromarray(rgba).transform((SIZE, SIZE), Image.Transform.AFFINE, affine, Image.Resampling.BICUBIC)
        art_mask = art.getchannel("A")
        if clear_old:
            old.paste(Image.fromarray(rgba[:, :, 3]), BOX[:2])
            background = Image.new("RGBA", destination.size, (5, 12, 25, 255))
            image = Image.composite(background, destination, old)
        image = Image.alpha_composite(image, art)
    roads_mask = Image.new("L", (SIZE, SIZE))
    draw = ImageDraw.Draw(roads_mask)
    for a, b in roads:
        draw.line((tuple(a), tuple(b)), fill=225, width=2)
    glow = roads_mask.filter(ImageFilter.GaussianBlur(2))
    image = Image.composite(Image.new("RGBA", image.size, (0, 81, 147, 255)), image, glow)
    image = Image.composite(Image.new("RGBA", image.size, (0, 153, 238, 255)), image, roads_mask)
    changed = ((np.asarray(art_mask) | np.asarray(glow) |
                np.asarray(roads_mask) | np.asarray(old)) != 0)
    return image, changed


def build(source, destination, layout, author, calibration, output, preview=None, *, source_sha=SOURCE_MAP):
    if source is not None and sha256(source).hexdigest() != source_sha:
        raise ValueError("Use the locally converted United atlas containing the original island")
    target_scale, target_origin = projection(calibration)
    roads, district = junction_edges(layout, author, target_scale, target_origin)
    if source is None:
        affine = None
        source_layers = [None, None]
        map_roads = np.concatenate((district, roads))
    else:
        affine = relation(target_scale, target_origin)
        source_full, source_tiles = tile_banks(source)
        source_layers = [decode(source[source_full:source_full + SIZE ** 2]), decode(read_radar(source, source_tiles))]
        map_roads = roads
    full, tiles = tile_banks(destination)
    destination_layers = [destination[full:full + SIZE ** 2], read_radar(destination, tiles)]
    layers = []
    changes = []
    for original, before in zip(source_layers, destination_layers):
        image, changed_pixels = atlas_layer(original, decode(before), affine, map_roads, source == destination)
        changed = changed_pixels.reshape(BLOCKS, 4, BLOCKS, 4).any(axis=(1, 3)).reshape(-1)
        if not 0 < changed.sum() < BLOCKS ** 2 / 10:
            raise ValueError("The map changes escaped the island or connection area")
        merged = np.frombuffer(before, dtype="u1").reshape(-1, 16).copy()
        merged[changed] = np.frombuffer(encode(image), dtype="u1").reshape(-1, 16)[changed]
        layers.append(merged.tobytes())
        changes.append(int(changed.sum()))
        if preview:
            channel = "world" if len(layers) == 1 else "radar"
            image.crop((490, 310, 720, 533)).save(preview.with_name(preview.name + "-" + channel + ".png"))

    result = bytearray(destination)
    result[full:full + SIZE ** 2] = layers[0]
    for tile, address in enumerate(tiles):
        for row in range(TILE // 4):
            offset = radar_offset(tile, row)
            result[address:address + TILE * 4] = layers[1][offset:offset + TILE * 4]
            address += TILE * 4
    if read_radar(result, tiles) != layers[1] or tile_banks(result) != (full, tiles):
        raise ValueError("Map or radar tile positions changed")
    with output.open("xb") as stream:
        stream.write(result)
    return {"sha256": sha256(result).hexdigest(), "changedBlocksFullMapThenRadar": changes,
            "radarTiles": len(tiles), "connectorEdges": len(roads),
            "sourceMap": source_sha if source is not None else None,
            "districtEdgesDrawn": len(district) if source is None else 0}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Converted United atlas, or - to draw the saved road graph")
    for arg in ("destination", "layout", "author", "calibration", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--preview", type=Path)
    args = parser.parse_args()
    source = None if args.source == Path("-") else args.source.read_bytes()
    print(json.dumps(build(source, args.destination.read_bytes(), args.layout.read_bytes(),
                           json.loads(args.author.read_bytes()), json.loads(args.calibration.read_bytes()),
                           args.output, args.preview)))
