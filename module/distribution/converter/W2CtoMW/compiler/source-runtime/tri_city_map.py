"""Bake the original W2C map and UC district/radar art into an optional native TPK."""
from io import BytesIO
import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory

import numpy as np
from PIL import Image, ImageDraw
from bundle import Reader
from native_models import descendants
from native_textures import envelope
from terrain_compile import Container
from tri_city_bay import road_world, yaw_matrix
from world_map_compile import bh

SPAN = 3072
SIZE = 2048
SHIFT = (512, -240)
ART_LAYERS = (("WORLDMAPDISTRICTVIEW_CHOP", 3, 1024), ("MINI_MAP_MW2_CHOP", 16, 192))

def native_art(textures, prefix, tiles, tile_size):
    atlas = Image.new("RGBA", (tiles * tile_size,) * 2)
    found = set()
    for key, row in textures.entries.items():
        name = row["metadata"]["texture"]["Name"]
        if not name.startswith(prefix):
            continue
        number = int(name[len(prefix):])
        if number in found: raise ValueError("Duplicate UC map tile")
        tile = Image.open(BytesIO(textures.get(key))).convert("RGBA")
        tile = tile.resize((tile_size, tile_size), Image.Resampling.LANCZOS)
        atlas.paste(tile, (number % tiles * tile_size, number // tiles * tile_size))
        found.add(number)
    if found != set(range(tiles * tiles)): raise ValueError("Incomplete UC map")
    return atlas

def encode(image):
    out = BytesIO()
    image.convert("RGBA").save(out, format="DDS", pixel_format="DXT5")
    return out.getvalue()[128:]


def prepare_city_art(textures, calibration, prefix, tiles, tile_size):
    raw = native_art(textures, prefix, tiles, tile_size)
    fit = json.loads((calibration / f"{prefix}-calibration.json").read_bytes())
    factor = raw.width / fit["sourceSize"]
    scale = (np.array(fit["scale"]) * factor).tolist()
    origin = (np.array(fit["origin"]) * factor).tolist()
    art = raw.convert("L")
    if prefix.startswith("MINI"):
        luma = np.asarray(art, dtype=np.uint16)
        alpha = np.asarray(raw.getchannel("A"))
        art = Image.fromarray((luma * alpha // 255).astype("u1"))
        art = art.point(lambda v: max(0, min(215, (v - 18) * 1.05)))
    else:
        art = art.point(lambda v: max(0, min(210, (v - 6) * 1.65)))
    return art, scale, origin


def build_art_pack(uc, calibration, output):
    """Keep only converted grayscale atlases and their projection data."""
    if output.exists() or not output.parent.is_dir():
        raise ValueError("Choose a new converted atlas pack directory")
    with TemporaryDirectory(dir=output.parent, prefix=".city-art-") as folder:
        pending = Path(folder)
        manifest = {}
        with closing(Container(uc, "textures")) as textures:
            for prefix, tiles, tile_size in ART_LAYERS:
                image, scale, origin = prepare_city_art(textures, calibration, prefix, tiles, tile_size)
                path = pending / f"{prefix}.png"
                image.save(path, optimize=True)
                manifest[prefix] = {"sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                                    "scale": scale, "origin": origin}
        (pending / "atlas.json").write_text(json.dumps({"schema": 1, "layers": manifest}, indent=2),
                                           encoding="utf-8")
        for prefix, tiles, tile_size in ART_LAYERS:
            load_city_art(pending, manifest, prefix, tiles * tile_size)
        pending.rename(output)


def load_city_art(pack, manifest, prefix, width):
    item = manifest[prefix]
    path = pack / f"{prefix}.png"
    if path.stat().st_size > width * width * 2:
        raise ValueError("Converted city atlas exceeds the image budget")
    payload = path.read_bytes()
    if hashlib.sha256(payload).hexdigest() != item["sha256"]:
        raise ValueError("Converted city atlas fingerprint differs")
    with Image.open(BytesIO(payload)) as image:
        if image.format != "PNG" or image.mode != "L" or image.size != (width, width):
            raise ValueError("Unexpected converted city atlas format")
        art = image.copy()
    scale, origin = item["scale"], item["origin"]
    if (np.shape(scale) != (2,) or np.shape(origin) != (2,) or not np.isfinite([scale, origin]).all()
            or any(not 0.01 <= value <= 2 for value in scale)):
        raise ValueError("Invalid converted city atlas projection")
    return art, scale, origin


def art_layers(uc, calibration, preconverted):
    if preconverted:
        manifest = json.loads((uc / "atlas.json").read_bytes())
        if manifest.get("schema") != 1 or set(manifest["layers"]) != {row[0] for row in ART_LAYERS}:
            raise ValueError("Incomplete converted city atlas pack")
        for prefix, tiles, tile_size in ART_LAYERS:
            yield prefix, *load_city_art(uc, manifest["layers"], prefix, tiles * tile_size)
    else:
        with closing(Container(uc, "textures")) as textures:
            for prefix, tiles, tile_size in ART_LAYERS:
                yield prefix, *prepare_city_art(textures, calibration, prefix, tiles, tile_size)

def city_pixel_transform(placement, source_scale, source_origin, world_scale, world_origin):
    """Compose the inverse of the city placement with both atlas calibrations."""
    rotation = yaw_matrix(placement.get("yawDegrees", 0))[:2, :2]
    city_to_art = np.diag(source_scale) @ rotation.T
    world_from_pixel = 1 / np.asarray(world_scale)
    linear = city_to_art @ np.diag(world_from_pixel)
    origin = -np.asarray(world_origin) * world_from_pixel
    offset = source_origin + city_to_art @ (origin - placement["translation"][:2])
    return (linear[0, 0], linear[0, 1], offset[0], linear[1, 0], linear[1, 1], offset[1])


def main(world, native, uc, evidence, road_master, output, city_world=None, preview=None, preconverted=False,
         authored_route=None):
    with closing(Reader(world)) as bundle:
        original = bundle.read(70, "world-and-radar-map")
        cal = json.loads(bundle.read(71, "world-and-radar-calibration"))
    sx, ox, sy, oy = cal["parameters"]
    base = Image.open(BytesIO(original)).convert("RGB")
    zoom = SIZE / SPAN
    # Both atlases and TrackInfo share a single world-to-map transform.
    bx = (6016*sx + ox + SHIFT[0])*zoom
    by = (546*sy + oy + SHIFT[1])*zoom
    base = base.transform((SIZE,SIZE),Image.Transform.AFFINE,
        (1/zoom,0,-SHIFT[0],0,1/zoom,-SHIFT[1]),Image.Resampling.BICUBIC)
    route = []
    if city_world is None:
        placement = json.loads((evidence/"placement.json").read_bytes())
    else:
        with closing(Reader(city_world)) as city:
            definition = json.loads(city.read(1, "world-definition"))
            receipt = json.loads(city.read(99, "audit/bridge-route"))
        if definition["runtime"] != "TriCityBay" or definition["bridgeAnchor"]["bridgeNode"] != receipt["bridgeNode"]:
            raise ValueError("Tri-City Bay map placement and connector differ")
        placement = {"translation": definition["translation"], "yawDegrees": definition["yawDegrees"],
                     "bridgeNode": receipt["bridgeNode"]}
        route = receipt["route"]
        if len(route) < 2 or not np.isfinite(route).all():
            raise ValueError("Invalid road alignment in Tri-City Bay map")
    approach = []
    if authored_route is None:
        # Trace the approach to the prototype for prototype builds.
        roads, edges, _ = road_world(road_master)
        path = []
        node, previous = placement["bridgeNode"], None
        while node not in path:
            path.append(node)
            choices = set(edges[(edges==node).any(1)].ravel()) - {node, previous}
            if len(choices) != 1:
                break
            previous, node = node, choices.pop()
        approach = [(float(x * sx * zoom + bx), float(by - y * sy * zoom)) for x, y, _ in roads[path]]
        if route and np.linalg.norm(np.asarray(route[0]) - roads[path[0]]) > .1:
            raise ValueError("The Tri-City Bay prototype connector differs from its approach")
    else:
        route = authored_route
    connector = [(float(x * sx * zoom + bx), float(by - y * sy * zoom)) for x, y, _ in route]
    if any(not (0 <= x < SIZE and 0 <= y < SIZE) for x, y in connector):
        raise ValueError("The Tri-City Bay connector does not fit the map approach and canvas")
    draw = ImageDraw.Draw(base)
    if approach:
        draw.line(approach, fill=(136,136,136), width=2)
    if connector:
        draw.line(connector, fill=(136,136,136), width=2)
    maps = []
    for prefix, art, (us, vs), origin in art_layers(uc, evidence, preconverted):
        transform = city_pixel_transform(placement, (us, -vs), origin, (sx*zoom, -sy*zoom), (bx, by))
        data = art.transform((SIZE,SIZE), Image.Transform.AFFINE, transform, Image.Resampling.BICUBIC)
        addon = np.array(data)
        # Preserve the existing northern world. Fade only the decorative land at
        # the upper edge of the UC map, entirely north of its first road.
        if city_world is None:
            top_px = by - placement["landing"][1]*sy*zoom
            fade = np.clip((np.arange(SIZE)-top_px+32)/32,0,1)[:,None]
            addon = np.uint8(addon*fade)
        rgb = np.maximum(np.array(base), addon[:,:,None])
        image = Image.fromarray(rgb)
        if preview is not None:
            image.save(preview/(prefix+"-combined.png"))
        maps.append(encode(image))
    payload=bytearray(native.read_bytes())
    descriptors=envelope(payload)[0x33310004]
    offsets={struct.unpack_from("<I",descriptors,i+36)[0]:struct.unpack_from("<I",descriptors,i+48)[0] for i in range(0,len(descriptors),124)}
    ranges=[(a,b) for k,o,a,b in descendants(payload,0,len(payload)) if k==0x33320002]
    if len(ranges)!=1: raise ValueError("Source TPK pixel bank")
    pos,end=ranges[0];start=(pos+127)&~127
    if payload[start:start+2048**2]!=original[128:] or end-start!=2*2048**2:raise ValueError("Wrong W2C TPK source")
    full = start+offsets[bh("W2V2_ORIGINAL_TRACK_MAP")]
    payload[full:full+SIZE**2]=maps[0]
    restored=bytearray(SIZE**2)
    for i in range(64):
        at=start+offsets[bh(f"W2V2_ORIGINAL_MINIMAP_{i}")]
        for row in range(64):
            src=((i//8*64+row)*512+(i%8)*64)*16
            payload[at+row*1024:at+(row+1)*1024]=maps[1][src:src+1024]
            restored[src:src+1024]=payload[at+row*1024:at+(row+1)*1024]
    if restored!=maps[1]:raise ValueError("Radar tiles could not be reconstructed")
    output.write_bytes(payload)
    print(json.dumps(dict(sha256=hashlib.sha256(payload).hexdigest(),nativeWidth=SIZE,sourceCanvas=SPAN,
        left=-6016-(ox+SHIFT[0])/sx, bottom=546+(oy+SHIFT[1]-SPAN)/sy, width=SPAN/((sx+sy)/2),
        pixelFromRender=[sx*zoom,bx,-sy*zoom,by],verifiedRadarTiles=64,
        connectorPoints=len(connector),yawDegrees=placement.get("yawDegrees", 0))))
if __name__=="__main__":
    import sys

    parser=argparse.ArgumentParser()
    if len(sys.argv) > 1 and sys.argv[1] == "pack-art":
        for name in ("uc", "calibration", "output"):
            parser.add_argument(name, type=Path)
        build_art_pack(**vars(parser.parse_args(sys.argv[2:])))
    else:
        for name in ("world","native","uc","evidence","road_master","output"):
            parser.add_argument(name, type=Path)
        parser.add_argument("--city-world", type=Path)
        parser.add_argument("--preview", type=Path)
        parser.add_argument("--preconverted", action="store_true")
        args = parser.parse_args()
        if args.preview is None and args.city_world is None and not args.preconverted:
            args.preview = args.evidence
        main(**vars(args))
