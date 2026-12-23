"""Build the paired coastline from the edited local worlds and their own textures."""

from collections import defaultdict
from contextlib import closing
from hashlib import sha256
from io import BytesIO
import json
import struct

import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components

from bundle import Reader, canonical
from rc7_bridge_scenery import VERTEX, draw_rows


LAND = 0x7642D3FB
SEA = 0x89AA62AC
CELL = 325
ATLAS_CELL = 32
ATLAS_SIDE = 32
HEADER = struct.Struct("<8s7I2f")
TILE = struct.Struct("<6f4I")
DRAW = struct.Struct("<3I6f")
SIZE_LIMIT = 24 * 1024**2
FOUNDATION_MATERIALS = ((0x10BD9B5D, 0x43132101), (0xA523768D, 0xA073E7F7))


def coordinates(points):
    return np.floor(points[:, :2] / CELL).astype("i4")


def texture_pixels(reader, region, material, ground):
    key = f"{'texture' if region else 'textures'}/{material:08x}"
    for kind in (32, 31):
        if reader.contains(kind, key):
            with Image.open(BytesIO(reader.read(kind, key))) as picture:
                return np.asarray(picture.convert("RGB").resize((28, 28), Image.Resampling.LANCZOS))
    return np.broadcast_to((94, 102, 81) if ground else (151, 146, 141), (28, 28, 3)).astype("u1")


def texture_record(key, image, levels):
    size = image.width
    mips = []
    for mip in range(levels):
        encoded = BytesIO()
        image.resize((size >> mip,) * 2, Image.Resampling.BOX).save(encoded, format="DDS", pixel_format="DXT1")
        mips.append(encoded.getvalue()[128:])
    data = b"".join(mips)
    return struct.pack("<6I", key, size, size, levels, int.from_bytes(b"DXT1", "little"), len(data)) + data


def decimate(faces, ground, slot):
    # Snap the two surface classes independently. This preserves roof lines,
    # with coarser sampling on natural slopes.
    points = faces["p"]
    step = np.array((5, 5, 1.8) if ground else (2.5, 2.5, 2), dtype="f4")
    snapped = np.rint(points / step) * step
    normal = np.cross(snapped[:, 1] - snapped[:, 0], snapped[:, 2] - snapped[:, 0])
    keep = (normal * normal).sum(1) > 1
    if not keep.any():
        return faces[:0]
    view = faces[keep].copy()
    view["p"] = snapped[keep]
    view["p"][..., 2] -= .75
    view["normal"] = np.round(view["normal"], 3)
    view["uv"] = np.round(view["uv"], 4)
    view["sun"] = slot + 2
    col = view["color"]
    rgb = np.stack([(col >> 16) & 255, (col >> 8) & 255, col & 255], axis=-1)
    rgb = (169 + 86 * rgb / 255).astype("u4")
    view["color"] = 0xff000000 | (rgb[..., 0] << 16) | (rgb[..., 1] << 8) | rgb[..., 2]
    return view


def keep_coastal_massif(faces):
    """Reapply the saved Tri-City elevated fragment removal by connectivity."""
    low, high = np.array([550, -3700, 95]), np.array([1540, -3280, 220])
    points = faces["p"]
    nearby = np.flatnonzero(((points.max(1) >= low - 30) & (points.min(1) <= high + 30)).all(1))
    keep = np.ones(len(faces), dtype=bool)
    if not len(nearby):
        return keep
    subset = points[nearby]
    _, point_ids = np.unique(np.rint(subset.reshape(-1, 3) * 2).astype("i4"), axis=0, return_inverse=True)
    rows = np.repeat(np.arange(len(subset)), 3)
    nodes = np.concatenate((rows, point_ids + len(subset)))
    partners = np.concatenate((point_ids + len(subset), rows))
    skeleton = coo_matrix((np.ones(len(nodes), dtype=bool), (nodes, partners)),
                          shape=(len(subset) + int(point_ids.max()) + 1,) * 2).tocsr()
    _, components = connected_components(skeleton, directed=False)
    components = components[:len(subset)]
    inside = ((subset.min(1) >= low) & (subset.max(1) <= high)).all(1)
    attached = np.unique(components[~inside])
    keep[nearby] = np.isin(components, attached)
    return keep


def material_slot(reader, region, material, ground, atlas, slots):
    key = region, material
    if key not in slots:
        slot = len(slots)
        if slot >= ATLAS_SIDE**2:
            raise ValueError("海岸LODの材質数が上限を超えています。")
        pixels = texture_pixels(reader, region, material, ground)
        atlas.paste(Image.fromarray(np.pad(pixels, ((2, 2), (2, 2), (0, 0)), mode="wrap")),
                    (slot % ATLAS_SIDE * ATLAS_CELL, slot // ATLAS_SIDE * ATLAS_CELL))
        slots[key] = slot
    return slots[key]


def collect(reader, region, selections, allowed_cells, tiles, atlas, slots, baked=None):
    samples = {False: [], True: []}
    for section, materials in selections.items():
        key = f"section/{section}"
        override = baked / f"section-{section}.w2p" if baked else None
        if override is not None and override.is_file():
            page = override.read_bytes()
        elif reader.contains(21, key):
            page = reader.read(21, key)
        else:
            raise ValueError(f"海岸LODの原本区画がありません。セクション {section}")
        for material, _, _, _, faces in draw_rows(page):
            ground = materials.get(str(material))
            if ground is None:
                continue
            center = faces["p"].mean(1)
            use = (center[:, 2] >= -13) & (center[:, 2] < 600)
            if not use.any():
                continue
            faces = faces[use]
            cell = coordinates(faces["p"].mean(1))
            local = faces[np.fromiter((tuple(xy) in allowed_cells for xy in cell), dtype=bool, count=len(cell))]
            if region == 1:
                local = local[keep_coastal_massif(local)]
            positions = local["p"].reshape(-1, 3)
            samples[ground].append(positions[(positions[:, 2] > 1) & (positions[:, 2] < 450)])
            reduced = decimate(faces, ground, material_slot(reader, region, material, ground, atlas, slots))
            cell = coordinates(reduced["p"].mean(1))
            keys, index = np.unique(cell, axis=0, return_inverse=True)
            for ordinal, (x, y) in enumerate(keys):
                if (x, y) in allowed_cells:
                    tiles[region, int(x), int(y)].append(reduced[index == ordinal])
    return [np.concatenate(parts) for parts in samples.values()]


def make_foundation(samples, slots):
    """Close exposed shoreline bottoms using the local land and building heights."""
    points = np.concatenate(samples)
    step = 34.0
    origin = np.floor((points[:, :2].min(0) - 160) / step) * step
    dimensions = tuple(np.rint((points[:, :2].max(0) - origin) / step).astype("i4") + 6)
    heights = np.full(dimensions, np.nan)
    for positions, quantile, inset in zip(samples, (.055, .83), (5., 3.), strict=True):
        cells = np.rint((positions[:, :2] - origin) / step).astype("i4")
        keys = np.ravel_multi_index(cells.T, dimensions)
        order = np.lexsort((positions[:, 2], keys))
        index, start, count = np.unique(keys[order], return_index=True, return_counts=True)
        heights.flat[index] = positions[order[start + ((count - 1) * quantile).astype(int)], 2] - inset
    present = np.isfinite(heights)
    distance, nearest = ndimage.distance_transform_edt(~present, return_indices=True)
    continuous = ndimage.median_filter(heights[tuple(nearest)], size=3)
    land = ndimage.binary_closing(distance <= 1.05, iterations=2) | present
    outside, bank = ndimage.distance_transform_edt(~land, return_indices=True)
    surface = ndimage.gaussian_filter(continuous, .78) - 2
    surface = np.where(land, surface, np.maximum(-2.5, surface[tuple(bank)] *
                                                (1 - np.minimum(1, outside / 2.5)) - 2))
    x, y = np.indices(dimensions)
    xyz = np.stack((origin[0] + x * step, origin[1] + y * step, surface), axis=-1)
    keep = outside < 3.6
    cells = keep[:-1, :-1] | keep[1:, :-1] | keep[1:, 1:] | keep[:-1, 1:]
    grid = np.arange(x.size).reshape(dimensions)
    corners = np.stack((grid[:-1, :-1], grid[1:, :-1], grid[1:, 1:], grid[:-1, 1:]), axis=-1)[cells]
    triangles = corners[:, ((0, 1, 2), (0, 2, 3))].reshape(-1, 3)
    triangles = triangles[surface.ravel()[triangles].max(1) > -.5]
    gx, gy = np.gradient(surface, step)
    normals = np.stack((-gx, -gy, np.ones(dimensions)), axis=-1)
    normals /= np.linalg.norm(normals, axis=-1, keepdims=True)
    faces = np.zeros(triangles.shape, VERTEX)
    faces["p"] = xyz.reshape(-1, 3)[triangles]
    faces["normal"] = normals.reshape(-1, 3)[triangles]
    faces["uv"] = faces["p"][..., :2] / 42
    faces["sun"] = np.where(faces["normal"][..., 2].mean(1) > .81, slots[0] + 2, slots[1] + 2)[:, None]
    faces["color"] = 0xffc3c6b8
    return faces


def encode(tiles, foundations, atlas, water):
    parts = []
    city_keys = sorted(key for key in tiles if key[0] == 1)
    if city_keys:
        city = [np.concatenate(tiles[key]) for key in city_keys]
        keep = keep_coastal_massif(np.concatenate(city))
        first = 0
        for key, faces in zip(city_keys, city, strict=True):
            tiles[key] = [faces[keep[first:first + len(faces)]]]
            first += len(faces)
    headers, draws, vertices, indices, keys = [], [], [], [], []
    vertex_offset = index_offset = 0
    count = [0] * 4
    for key in sorted(tiles.keys() | foundations.keys()):
        sections = tiles.get(key, ())
        if not sections:
            sections = (foundations[key][:0],)
        faces = np.concatenate(sections)
        spatial = faces["p"].copy().view("V12").reshape(-1, 3)
        _, chosen = np.unique(np.sort(spatial, axis=1), return_index=True, axis=0)
        faces = faces[np.sort(chosen)]
        if key[0] < 2 and len(faces) > 620:
            points = faces["p"]
            area = np.linalg.norm(np.cross(points[:, 1] - points[:, 0], points[:, 2] - points[:, 0]), axis=1)
            # Keep the largest silhouette faces and sample small details throughout the tile.
            top = np.argsort(area, kind="stable")[-440:]
            details = np.setdiff1d(np.arange(len(faces)), top, assume_unique=False)
            faces = faces[np.sort(np.r_[top, details[np.linspace(0, len(details) - 1, 180).astype(int)]])]
        if key in foundations:
            faces = np.concatenate((faces, foundations[key]))
        if not len(faces):
            continue
        raw, remap = np.unique(faces.reshape(-1).view("V40"), return_inverse=True)
        points = raw.view(VERTEX)["p"]
        bounds = (*points.min(0), *points.max(0))
        keys.append(",".join(map(str, key)))
        headers.append(TILE.pack(*bounds, len(draws), 1, 0, 0))
        material = LAND if key[0] < 2 else SEA
        draws.append(DRAW.pack(material, index_offset, remap.size, *bounds))
        vertices.append(raw.tobytes())
        indices.append((remap + vertex_offset).astype("<u4").tobytes())
        vertex_offset += len(raw)
        index_offset += remap.size
        count[key[0]] += len(faces)
    if min(count[:2]) < 1000:
        raise ValueError("海岸LODの両岸の頂点が不足しています。")
    header = HEADER.pack(b"W2DLOD1\0", 1, len(keys), 0, len(keys), vertex_offset, index_offset, 2, 580, 4000)
    tail = (texture_record(LAND, atlas, 4), texture_record(SEA, water, 4))
    for rows in (headers, draws, vertices, indices, tail):
        parts.extend(rows)
    bank = b"".join((header, *parts))
    if len(bank) > SIZE_LIMIT:
        raise ValueError("海岸LODが描画メモリの上限を超えています。")
    return bank, keys, count


def build(base, city, recipes, project, baked=None):
    """Generate the runtime resources. The recipe contains only selections."""
    path = recipes / "coastal-selection.json"
    selection = json.loads(path.read_bytes())
    atlas = Image.new("RGB", (ATLAS_CELL * ATLAS_SIDE,) * 2, (126, 126, 120))
    slots = {}
    tiles = defaultdict(list)
    foundations = {}
    with closing(Reader(base)) as rockport, closing(Reader(city)) as bay:
        generation = rockport.build.hex()
        for region, reader in enumerate((rockport, bay)):
            cells = {tuple(cell) for cell in selection["cells"][region]}
            samples = collect(reader, region, selection["sections"][region], cells, tiles, atlas, slots,
                              baked if region == 1 else None)
            support_slots = [material_slot(reader, region, material, True, atlas, slots)
                             for material in FOUNDATION_MATERIALS[region]]
            support = make_foundation(samples, support_slots)
            cells = coordinates(support["p"].mean(1))
            for x, y in np.unique(cells, axis=0):
                foundations[region, int(x), int(y)] = support[(cells == (x, y)).all(1)]
        water = Image.fromarray(texture_pixels(rockport, 0, SEA, False)).resize((128, 128))
        for section in selection["waterPages"]:
            for material, _, _, _, faces in draw_rows(rockport.read(21, f"section/{section}")):
                if material != SEA:
                    continue
                use = (np.abs(faces["p"][..., 2]) < 1).all(1)
                layer = faces[use].copy()
                layer["p"][..., 2] -= .45
                if len(layer):
                    # The native sea pages already contain the selected asset and UVs.
                    tiles[3, section, 0].append(layer)
    bank, keys, counts = encode(tiles, foundations, atlas, water)
    meta = {"schema": 2, "generation": generation, "authoredProjectSha256": project,
            "sha256": sha256(bank).hexdigest(), "keys": keys, "faceCounts": counts,
            "horizonMeters": 9000, "pairedCoast": True}
    return {(51, "environment/coastal-lod"): bank, (51, "environment/coastal-lod-manifest"): canonical(meta)}
