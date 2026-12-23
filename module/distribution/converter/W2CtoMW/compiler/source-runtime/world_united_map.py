"""Build the native MW world map and radar from a local World United map original."""

import argparse
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

from native_models import descendants
from native_textures import envelope
from tri_city_map import SIZE, SPAN, SHIFT, encode
from world_map_compile import bh
from world_united_roads import fingerprint


UNITED_MAP_SHA = "37d11d95c162a43861cc9a4688cecb065a065c4b0419ee8c242302aad53ca2da"
# Projection of the pinned mapgadget atlas against the United CARP graph in native coordinates.
UNITED_AFFINE = (.18378006, 1095.86402, .18376722, 871.67043)
TILE = SIZE // 8
BLOCKS = SIZE // 4
USEFUL_MAP_ROWS = 1120
TCB_BLUE = [(0, 0, 0), (3, 17, 39), (1, 58, 113), (0, 117, 193), (0, 181, 250)]


def decode(blocks):
    header = bytearray(128)
    header[:4] = b"DDS "
    struct.pack_into("<7I", header, 4, 124, 0x81007, SIZE, SIZE, SIZE ** 2, 0, 1)
    struct.pack_into("<2I4s", header, 76, 32, 4, b"DXT5")
    struct.pack_into("<I", header, 108, 0x1000)
    return Image.open(BytesIO(header + blocks)).convert("RGBA")


def tile_banks(data):
    descriptors = envelope(data)[0x33310004]
    slots = {struct.unpack_from("<I", descriptors, i + 36)[0]:
             struct.unpack_from("<3I", descriptors, i + 48)[::2]
             for i in range(0, len(descriptors), 124)}
    ranges = [(a, b) for kind, _, a, b in descendants(data, 0, len(data)) if kind == 0x33320002]
    if len(ranges) != 1:
        raise ValueError("Expected one native map pixel bank")
    start, stop = ranges[0]
    start = (start + 127) & ~127
    full, n = slots[bh("W2V2_ORIGINAL_TRACK_MAP")]
    if n != SIZE ** 2 or stop - start != 2 * n:
        raise ValueError("Unexpected world map pixel bank dimensions")
    radar = [slots[bh(f"W2V2_ORIGINAL_MINIMAP_{i}")] for i in range(64)]
    if any(size != TILE ** 2 or offset + size > stop - start for offset, size in radar):
        raise ValueError("Invalid radar tile range")
    regions = sorted([(full, n), *radar])
    if regions[0][0] != 0 or regions[-1][0] + regions[-1][1] != stop - start or any(
        offset + size != after for (offset, size), (after, _) in zip(regions, regions[1:])
    ):
        raise ValueError("Overlapping or missing native map texture slots")
    return start + full, [start + offset for offset, _ in radar]


def radar_offset(tile, row):
    x, y = tile % 8, tile // 8
    stride = TILE // 4
    return ((y * stride + row) * BLOCKS + x * stride) * 16


def read_radar(data, addresses):
    assembled = bytearray(SIZE ** 2)
    for tile, address in enumerate(addresses):
        for row in range(TILE // 4):
            offset = radar_offset(tile, row)
            assembled[offset:offset + TILE * 4] = data[address:address + TILE * 4]
            address += TILE * 4
    return assembled


def blue_city(image):
    luminance = np.asarray(image.convert("L"))
    levels = (0, 35, 81, 140, 255)
    palette = np.stack([np.interp(np.arange(256), levels, band) for band in zip(*TCB_BLUE)], axis=1).astype("u1")
    rgb = Image.fromarray(palette[luminance])
    rgb.putalpha(image.getchannel("A"))
    return rgb, luminance


def prepare(source, native, calibration, bridge=()):
    fingerprint(source, UNITED_MAP_SHA)
    original = Image.open(BytesIO(source)).convert("RGBA")
    if original.size != (2048, 2048):
        raise ValueError("Unexpected United atlas dimensions")
    # The mapgadget image stores UI artefacts below the map itself.
    original = original.crop((0, 0, 2048, USEFUL_MAP_ROWS))
    if bridge:
        # Fade the original's rectangular water/grid edge into TriCityBay's atlas.
        x, y = np.arange(original.width), np.arange(original.height)
        edge_x = np.minimum(x, original.width - 1 - x) / 36
        edge_y = np.minimum(y, original.height - 1 - y) / 36
        fade = np.minimum(1, np.minimum(edge_x[None, :], edge_y[:, None]))
        alpha = np.asarray(original.getchannel("A"))
        original.putalpha(Image.fromarray(np.uint8(fade * alpha)))
    sx, ox, sy, oy = calibration["parameters"]
    sx0, bx0, sy0, by0 = UNITED_AFFINE
    zoom = SIZE / SPAN if bridge else 1
    shift_x, shift_y = SHIFT if bridge else (0, 0)
    sx, bx, sy, by = sx * zoom, (6016 * sx + ox + shift_x) * zoom, sy * zoom, (546 * sy + oy + shift_y) * zoom
    united = original.transform((SIZE, SIZE), Image.Transform.AFFINE,
        (sx0 / sx, 0, bx0 - sx0 * bx / sx, 0, sy0 / sy, by0 - sy0 * by / sy),
        Image.Resampling.BICUBIC)
    mask = united.getchannel("A")
    if bridge:
        route = np.asarray(bridge, dtype=float)
        if route.ndim != 2 or route.shape[1] != 3 or len(route) < 2 or not np.isfinite(route).all():
            raise ValueError("Expected an ordered TriCityBay connector route in native (X, Y, Z)")
        protect = Image.new("L", (SIZE, SIZE), 0)
        points = [(float(z * sx + bx), float(x * sy + by)) for x, _, z in route]
        ImageDraw.Draw(protect).line(points, fill=255, width=11)
        protect = np.asarray(protect.filter(ImageFilter.MaxFilter(7)), dtype=np.uint16)
        mask = Image.fromarray((np.asarray(mask, dtype=np.uint16) * (255 - protect) // 255).astype("u1"))

    full, tiles = tile_banks(native)
    before = (native[full:full + SIZE ** 2], read_radar(native, tiles))
    united_pixels = np.asarray(mask) != 0
    if not united_pixels.any():
        raise ValueError("United atlas is outside the native calibration")
    layers = []
    changed_counts = []
    for bc3 in before:
        current = decode(bc3)
        changed_pixels = united_pixels
        if bridge:
            current, luminance = blue_city(current)
            changed_pixels = changed_pixels | (luminance != 0)
        changed = changed_pixels.reshape(BLOCKS, 4, BLOCKS, 4).any(axis=(1, 3)).reshape(-1)
        merged = Image.composite(united, current, mask)
        new_blocks = np.frombuffer(encode(merged), dtype="u1").reshape(-1, 16)
        result = np.frombuffer(bc3, dtype="u1").reshape(-1, 16).copy()
        result[changed] = new_blocks[changed]
        layers.append(result.tobytes())
        changed_counts.append(int(changed.sum()))

    output = bytearray(native)
    output[full:full + SIZE ** 2] = layers[0]
    for tile, address in enumerate(tiles):
        for row in range(TILE // 4):
            offset = radar_offset(tile, row)
            output[address:address + TILE * 4] = layers[1][offset:offset + TILE * 4]
            address += TILE * 4
    if read_radar(output, tiles) != layers[1]:
        raise ValueError("Native radar tile reassembly differs")
    return output, {
        "sourceSha256": UNITED_MAP_SHA, "baseSha256": sha256(native).hexdigest(),
        "sha256": sha256(output).hexdigest(), "triCityBayAtlas": bool(bridge),
        "triCityBayRecolored": bool(bridge),
        "protectedConnectorPoints": len(bridge), "radarTilesVerified": len(tiles),
        "changedBc3BlocksFullMapThenRadar": changed_counts,
        "unchangedBc3BlocksFullMapThenRadar": [BLOCKS ** 2 - count for count in changed_counts],
        "nativePixelFromXZ": [sx, bx, sy, by],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("original", "native", "calibration", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--bridge-route", type=Path, help="TriCityBay native connector route JSON")
    args = parser.parse_args()
    bridge = json.loads(args.bridge_route.read_bytes()) if args.bridge_route else ()
    if args.bridge_route and not bridge:
        parser.error("TriCityBay connector route is empty")
    result, summary = prepare(args.original.read_bytes(), args.native.read_bytes(),
                              json.loads(args.calibration.read_bytes()), bridge)
    with args.output.open("xb") as stream:
        stream.write(result)
    args.output.with_suffix(".map.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
