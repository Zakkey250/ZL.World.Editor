"""Audit ZL Undercover assets and bake shader-bound opacity to straight-alpha BC3.

Input pairs come from undercover-materials.json. Never infer transparency from
a diffuse texture name or bake an overlay into an unrelated UV domain. This
module writes a staging directory only. The caller owns the project writer.
"""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image

if __package__:
    from .compile_assembly import to_dds
else:
    from compile_assembly import to_dds


LAYERS = ("Terrain", "Roads", "Buildings", "Props", "Plants", "Signs", "Water",
          "Backdrop", "Shadows", "RaceBarriers", "PlacementGround", "BarrierWalls",
          "AssetLibrary", "TunnelRoof", "RoadMarkings", "BaseTerrain")
BLOCKS = {b"DXT1": 8, b"DXT3": 16, b"DXT5": 16}
ALPHA_CUTOFF = 108  # First representable byte >= 0.42 in the editor

# Lane dashes and crosswalk stripes occupy red in these source-bound masks.
# Green is weak on the paint and even inverted on diagonal hatching. Restrict
# this to observed diffuse/mask families so other UC _M roles remain unchanged.
RED_PAINT_MASKS = {
    "WL": {"WL"}, "YL": {"YL"}, "WLCONC": {"WLCONC"}, "YLCONC": {"YLCONC"},
    "WDIAL": {"WDIAL"}, "WVDIAL": {"WDIAL", "WVDIAL"}, "YDIAL": {"YDIAL"},
    "PED": {"PED"}, "CARSTALL": {"CARSTALL"}, "PAVBOVERLAY": {"PAVBOVERLAY"},
    "PAVBOVERLAYCAP": {"PAVBOVERLAYCAP"},
}


def road_mask_channel(name, mask_name):
    color, mask = name.split("_"), mask_name.split("_")
    if (len(color) == 4 and len(mask) == 5 and color[0] == mask[0] == "TRN"
            and color[-1] == "D" and mask[-1] == "M"
            and mask[1] in RED_PAINT_MASKS.get(color[1], ())):
        return "R"
    return "G"


def _size(w, h, codec):
    if codec == b"RGBA":
        return w * h * 4
    return ((w + 3) // 4) * ((h + 3) // 4) * BLOCKS[codec]


def _levels(raw):
    w, h, codec, alpha, count = struct.unpack_from("<II4sII", raw)
    if not (0 < w <= 8192 and 0 < h <= 8192 and 0 < count <= max(w, h).bit_length()):
        raise ValueError("Invalid Undercover texture size or mip count")
    if codec not in BLOCKS and codec != b"RGBA":
        raise ValueError(f"Unsupported Undercover codec {codec!r}")
    at = 20
    chain = {}
    for _ in range(count):
        end = at + _size(w, h, codec)
        if end > len(raw):
            raise ValueError("Truncated Undercover mip chain")
        chain[w, h] = raw[at:end]
        w, h, at = max(1, w // 2), max(1, h // 2), end
    return codec, alpha, chain


def _decode(size, codec, pixels):
    raw = struct.pack("<II4sII", *size, codec, 0, 1) + pixels
    with Image.open(BytesIO(to_dds(raw)[0])) as image:
        return image.convert("RGBA")


def _fit_alpha(values, cutout):
    """Choose the lower-error BC3 palette in each block, keeping cutout edges."""
    lo, hi = values.min(1), values.max(1)
    inner_hi = np.where(values == 255, 0, values).max(1)
    inner_lo = np.minimum(inner_hi, np.where(values == 0, 255, values).min(1))
    palettes = [
        np.stack([hi, lo] + [(hi * (7 - i) + lo * i) // 7 for i in range(1, 7)], 1),
        np.stack([inner_lo, inner_hi] + [(inner_lo * (5 - i) + inner_hi * i) // 5
                 for i in range(1, 5)] + [np.zeros_like(lo), np.full_like(lo, 255)], 1),
    ]
    best = np.full(len(values), np.iinfo(np.int32).max)
    encoded = np.zeros(len(values), dtype="<u8")
    shifts = np.arange(16, dtype="<u8") * 3 + 16
    for palette in palettes:
        errors = (values[:, :, None] - palette[:, None, :]).astype("i4") ** 2
        if cutout:
            mismatch = ((values[:, :, None] >= ALPHA_CUTOFF) != (palette[:, None, :] >= ALPHA_CUTOFF))
            errors += mismatch * 65536
        indices = errors.argmin(2)
        score = np.take_along_axis(errors, indices[:, :, None], 2).sum((1, 2))
        better = score < best
        best[better] = score[better]
        codes = np.bitwise_or.reduce(indices[better].astype("<u8") << shifts, axis=1)
        encoded[better] = codes | palette[better, 0].astype("<u8") | (palette[better, 1].astype("<u8") << 8)
    return encoded.view("u1").reshape(-1, 8)


def _encode(color, alpha, original, codec, cutout):
    w, h = alpha.size
    result = np.empty((_size(w, h, b"DXT5") // 16, 16), dtype="u1")
    # BC3 and four-color BC1 share an identical RGB payload. Retain it as-is.
    copy = np.zeros(len(result), dtype=bool)
    if original is not None and codec in BLOCKS:
        rgb = np.frombuffer(original, "u1").reshape(-1, BLOCKS[codec])[:, -8:]
        if codec == b"DXT1":
            endpoints = rgb[:, :4].view("<u2")
            copy = endpoints[:, 0] > endpoints[:, 1]
        else:
            copy[:] = True
        result[copy, 8:] = rgb[copy]
    if not copy.all():
        buf = BytesIO()
        color.convert("RGBA").save(buf, format="DDS", pixel_format="DXT5")
        data = buf.getvalue()
        if data[84:88] != b"DXT5" or len(data) != 128 + result.nbytes:
            raise ValueError("Pillow failed to encode a BC3 mip")
        result[~copy, 8:] = np.frombuffer(data, "u1", offset=128).reshape(-1, 16)[~copy, 8:]
    padded = np.pad(np.asarray(alpha), ((0, -h % 4), (0, -w % 4)), mode="edge")
    values = padded.reshape((h + 3) // 4, 4, (w + 3) // 4, 4).transpose(0, 2, 1, 3).reshape(-1, 16)
    for at in range(0, len(result), 8192):
        result[at:at+8192, :8] = _fit_alpha(values[at:at+8192].astype("i2"), cutout)
    return result.tobytes()


def _sample(chain, codec, size, channel):
    original = chain.get(size)
    native_size = size if original is not None else min(
        chain, key=lambda s: max(size[0] / s[0], size[1] / s[1], s[0] / size[0], s[1] / size[1]))
    image = _decode(native_size, codec, chain[native_size])
    image = image.getchannel(channel) if channel in ("R", "G") else image.convert(channel)
    if native_size != size:
        # Preserve the highest source sampling grid, including foliage masks
        # four times larger than the color map.
        image = image.resize(size, Image.Resampling.BILINEAR)
    return image


def bake_texture(color_raw, mask_raw, *, kind="opacity", glow_uv=False, paint_channel="G"):
    """Combine authored _D + _O or an identified paint channel into a native .texture."""
    if kind not in ("opacity", "paint", "blend"):
        raise ValueError(f"Unverified UC shader channel: {kind}")
    if paint_channel not in ("R", "G"):
        raise ValueError("Unknown UC road mask channel")
    fmt, _, colors = _levels(color_raw)
    mask_fmt, _, masks = _levels(mask_raw)
    cw, ch = next(iter(colors))
    mw, mh = next(iter(masks))
    if cw * mh != mw * ch:
        if kind != "blend" or not glow_uv:
            raise ValueError("Mask and diffuse UV aspect ratios differ")
        # mw2_car_heaven uses a single normalized UV pair. Some luminous
        # windows bind a square opacity map to a rectangular diffuse atlas.
        # Preserve the diffuse aspect ratio and both maps' texel densities.
        scale = max((mw + cw - 1) // cw, (mh + ch - 1) // ch, 1)
        size = cw * scale, ch * scale
    else:
        size = max(cw, mw), max(ch, mh)
    count = max(size).bit_length()
    result = bytearray(struct.pack("<II4sII", *size, b"DXT5", 1 if kind == "opacity" else 2, count))
    # Source mips supersede generated ones. Filter the missing tail from the
    # last available mip using premultiplied averaging, then store straight RGBA.
    previous = None
    for _ in range(count):
        if previous is not None and size not in colors and size not in masks:
            previous = previous.resize(size, Image.Resampling.BOX)
            color, alpha = previous.convert("RGB"), previous.getchannel("A")
        else:
            color = _sample(colors, fmt, size, "RGB")
            alpha = _sample(masks, mask_fmt, size, paint_channel if kind == "paint" else "L")
            previous = color.copy()
            previous.putalpha(alpha)
        result.extend(_encode(color, alpha, colors.get(size), fmt, kind == "opacity"))
        size = max(1, size[0] // 2), max(1, size[1] // 2)
    return bytes(result)


def _digest(data):
    return sha256(data).hexdigest()


def _read_json(path):
    return json.loads(path.read_bytes())


def _save_json(path, data):
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def _verify_mask(baked, original, kind, paint_channel="G"):
    fmt, _, levels = _levels(baked)
    mask_fmt, _, masks = _levels(original)
    levels_checked = pixels = flips = delta = 0
    report = {}
    for size, data in levels.items():
        decoded = np.asarray(_decode(size, fmt, data).getchannel("A"))
        if not report:
            report.update(width=size[0], height=size[1], mipCount=len(levels),
                          alphaRange=[int(decoded.min()), int(decoded.max())],
                          alphaCoverage=float((decoded >= ALPHA_CUTOFF).mean()))
        if size not in masks and levels_checked:
            continue
        expected = np.asarray(_sample(masks, mask_fmt, size, paint_channel if kind == "paint" else "L"))
        levels_checked += 1
        pixels += expected.size
        flips += int(np.count_nonzero((decoded >= ALPHA_CUTOFF) != (expected >= ALPHA_CUTOFF)))
        delta += int(np.abs(decoded.astype("i2") - expected).sum())
    if kind == "opacity" and flips:
        raise ValueError(f"BC3 cutout coverage changed at {flips} pixels")
    report.update(checkedMips=levels_checked, checkedPixels=pixels, meanAlphaError=delta / pixels,
                  cutoutChanges=flips if kind == "opacity" else None)
    return report


def bake_plan(native, sidecar, output):
    """Emit global-safe, per-material and road-overlay payloads in separate sets."""
    native, sidecar, output = map(Path, (native, sidecar, output))
    records = _read_json(sidecar / "undercover-materials.json")
    if records["sourceGame"] != "undercover" or records["schema"] != 1:
        raise ValueError("Expected an Undercover material binding table")
    if not (native / "world.json").is_file():
        raise ValueError("Missing native extraction")
    output.mkdir(parents=True, exist_ok=True)
    result = dict(schema=1, sourceGame="undercover", sourceHashes=_read_json(native / "world.json")["sourceHashes"],
                  materials=[], variants=[], paint=[], skipped=[])
    usage = defaultdict(set)
    pairs = defaultdict(list)
    for row in records["modelMaterials"]:
        source, mask, kind = row["texture"], row["mask"], row["kind"]
        usage[source].add((mask, kind))
        if not mask or kind not in ("opacity", "blend", "road"):
            continue
        if row["source"] != source or row["slots"][0] != source or mask not in row["slots"]:
            raise ValueError(f"Inconsistent UC material at {row['model']:08x}/{row['index']}")
        # Tunnel roads insert the tunnel illumination map before the paint mask.
        slot = 3 if row["effect"] in (0x64B9573B, 0x0CAD599E) else 2
        if kind == "road" and (row["slots"][slot] != mask or not row["maskName"].endswith("_M")):
            raise ValueError(f"UC paint mask is not bound to slot {slot}")
        if kind != "road" and not row["maskName"].endswith("_O"):
            raise ValueError("UC opacity is not bound to an _O mask")
        pairs[source, mask, kind].append(row)
    for (source, mask, original_kind), rows in sorted(pairs.items()):
        row = rows[0]
        kind = "paint" if original_kind == "road" else original_kind
        group = "paint" if kind == "paint" else "materials" if len(usage[source]) == 1 else "variants"
        details = dict(texture=source, name=row["name"], mask=mask, maskName=row["maskName"], kind=kind,
                       effects=sorted({r["effect"] for r in rows}), modelBindings=len(rows))
        native_file = native / "textures" / f"{source}.texture"
        color_file = sidecar / "textures" / f"{source}.texture"
        mask_file = sidecar / "textures" / f"{mask}.texture"
        if not native_file.is_file() or not color_file.is_file() or not mask_file.is_file():
            result["skipped"].append(dict(details, reason="unmounted or unavailable source"))
            continue
        color, opacity = color_file.read_bytes(), mask_file.read_bytes()
        if native_file.read_bytes() != color:
            raise ValueError(f"Different native diffuse bytes at {row['name']}")
        if kind == "opacity":
            state = 1, int(row["name"].startswith("ORG_GRASSLONG"))
        else:
            state = (2, 1) if kind == "paint" else (0, 1)
        channel = road_mask_channel(row["name"], row["maskName"]) if kind == "paint" else "G"
        if channel == "R":
            details["paintChannel"] = channel
        try:
            glow_uv = all(r["effect"] == 0x170E6EBF and r["slots"][:2] == r["direct"][:2] == [source, mask]
                          for r in rows)
            data = bake_texture(color, opacity, kind=kind, glow_uv=glow_uv, paint_channel=channel)
        except ValueError as error:
            if "aspect ratios" not in str(error):
                raise
            result["skipped"].append(dict(details, reason=str(error)))
            continue
        filename = f"{source}.texture" if group == "materials" else f"{group}-{source}-{mask}-{kind}.texture"
        (output / filename).write_bytes(data)
        checked = _verify_mask((output / filename).read_bytes(), opacity, kind, channel)
        # Some glass and rubber marks bind the same opacity shader as fences
        # but never reach the cutout threshold, even at full resolution.
        if kind == "opacity" and 0 < checked["alphaRange"][1] < ALPHA_CUTOFF:
            state = 0, 1
            details["softOpacity"] = True
        result[group].append(dict(details, file=filename, usage=state[0], blend=state[1],
                                  sha256=_digest(data), colorSha256=_digest(color), maskSha256=_digest(opacity),
                                  **checked))
    _save_json(output / "manifest.json", result)
    return result


def audit_native(native, sidecar=None):
    """Count rendered source triangles once and reconcile every model range."""
    native = Path(native)
    world = _read_json(native / "world.json")
    inventory, layers = {}, defaultdict(Counter)
    for path in (native / "textures").glob("*.texture"):
        data = path.read_bytes()
        fmt, alpha, chain = _levels(data)
        inventory[int(path.stem)] = dict(codec=fmt.decode(), size=next(iter(chain)),
                                        alpha=alpha, mips=len(chain), sha256=_digest(data),
                                        layers=Counter(), runs=0, faces=0)
    slots = defaultdict(set)
    if sidecar:
        for r in _read_json(Path(sidecar) / "undercover-materials.json")["modelMaterials"]:
            slots[r["model"], r["texture"], r["faces"]].add(r["kind"])
    counters, unresolved, kinds = Counter(), Counter(), Counter()
    by_layer = defaultdict(set)
    for page in world["pages"]:
        path = native / page["file"]
        mesh, at = path.read_bytes(), 4
        batches = Counter()
        for _ in range(struct.unpack_from("<I", mesh)[0]):
            flags, key, vertices, count = struct.unpack_from("<4I", mesh, at)
            at += 16 + (36 if flags >> 31 else 0)
            stride = 7 if flags >> 31 else 5
            points = np.frombuffer(mesh, "<f4", vertices * stride, at).reshape(-1, stride)
            at += vertices * stride * 4
            indices = np.frombuffer(mesh, "<u4", count, at)
            at += count * 4
            if count % 3 or not np.isfinite(points).all() or (count and indices.max() >= vertices):
                raise ValueError(f"Invalid geometry/UV in {path}")
            layer = LAYERS[flags & 255]
            if layer == "PlacementGround":
                counters["placementOnlyFaces"] += count // 3
                continue
            batches[layer, key] += count // 3
            counters["batches"] += 1
        if at != len(mesh):
            raise ValueError(f"Mesh length mismatch in {path}")
        cursor = Counter()
        for run in _read_json(path.with_suffix(".models.json")):
            key, n, layer = run["Texture"], run["Faces"], run["Layer"]
            if cursor[layer, key] != run["FirstFace"]:
                raise ValueError(f"Broken material runs in {path}")
            cursor[layer, key] += n
            counters["runs"] += 1
            counters["faces"] += n
            layers[layer].update(runs=1, faces=n)
            if sidecar:
                options = slots[run["Model"], key, n]
                kinds[next(iter(options)) if len(options) == 1 else "ambiguous" if options else "absent"] += 1
            if key in inventory:
                item = inventory[key]
                item["name"] = run["TextureName"]
                item["layers"][layer] += n
                item["runs"] += 1
                item["faces"] += n
                by_layer[layer].add(key)
            elif key == 0:
                layers[layer]["zeroMaterialFaces"] += n
            else:
                unresolved[f"{page['id']}/{key:08x}/{run['Name']}"] += n
                layers[layer]["missingFaces"] += n
        if cursor != batches:
            raise ValueError(f"Material counts differ from native page {path}")
        counters["pages"] += 1
    for name, ids in by_layer.items():
        layers[name]["textures"] = len(ids)
    return dict(version=world["extractorVersion"], sourceHashes=world["sourceHashes"], totals=counters,
                textureCount=len(inventory), layers=layers, materialKinds=kinds, missing=unresolved,
                textures={f"{k:08x}": v for k, v in sorted(inventory.items())})


def audit_mounted(city, external=()):
    """Check the packed city Reader including legacy sections and DDS payloads."""
    bank = city.read(11, "effective-materials")
    n, stride = struct.unpack_from("<I4xI", bank, 12)
    if bank[:8] != b"W2MATB1\0" or stride != 88:
        raise ValueError("Invalid material bank")
    states = {}
    for i in range(n):
        key, *state = struct.unpack_from("<5I", bank, 128 + stride * i)
        if key in states:
            raise ValueError("Duplicate material key")
        states[key] = state
    draws, faces, totals, textures = Counter(), Counter(), Counter(), {}
    for identity, asset in city.assets.items():
        meta = asset["metadata"]
        if asset["kind"] == 32:
            key = int(meta["sourceTextureHash"], 16)
            dds = city.read_id(identity)
            h, w, levels = struct.unpack_from("<II8xI", dds, 12)
            codec = dds[84:88] if dds[84:88] != bytes(4) else b"RGBA"
            if dds[:4] != b"DDS " or not w or not h or levels > max(w, h).bit_length():
                raise ValueError(f"Invalid texture {key:08x}")
            required = 128 + sum(_size(max(1, w >> i), max(1, h >> i), codec) for i in range(max(1, levels)))
            if required > len(dds):
                raise ValueError(f"Truncated DDS {key:08x}")
            textures[key] = dict(name=meta.get("source", {}).get("texture", {}).get("Name"),
                                 native=meta.get("nativeTextureHash"), legacy=meta.get("ucTexture"),
                                 alphaState=states.get(key), size=[w, h], codec=codec.decode(),
                                 mips=levels, sha256=_digest(dds))
        elif asset["kind"] == 21:
            page = city.read_id(identity)
            if page[:8] != b"W2GPAGE2":
                raise ValueError("Unknown packed page format")
            count = struct.unpack_from("<I", page, 32)[0]
            start = struct.unpack_from("<Q", page, 64)[0]
            for i in range(count):
                key, indices = struct.unpack_from("<I12xI", page, start + i * 128 + 4)
                if indices % 3:
                    raise ValueError(f"Invalid packed triangle count in {meta['sourceSection']}")
                draws[key] += 1
                faces[key] += indices // 3
            totals["pages"] += 1
            totals["nativePages" if meta.get("nativeExtractorVersion") else "otherPages"] += 1
    totals.update(draws=draws.total(), faces=faces.total(), zeroMaterialFaces=faces[0],
                  referencedTextures=len(set(draws) - {0}), storedTextures=len(textures), bankEntries=len(states))
    for key, item in textures.items():
        item.update(draws=draws[key], faces=faces[key])
    refs = set(draws) - {0} - set(external)
    return dict(build=city.build.hex(), totals=totals,
                missingTextures=sorted(f"{key:08x}" for key in refs - textures.keys()),
                missingStates=sorted(f"{key:08x}" for key in refs - states.keys()),
                textures={f"{key:08x}": item for key, item in sorted(textures.items())})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path)
    parser.add_argument("sidecar", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    report = audit_native(args.native, args.sidecar)
    plan = bake_plan(args.native, args.sidecar, args.output)
    _save_json(args.output / "native-audit.json", report)
    print(report["totals"], {k: len(plan[k]) for k in ("materials", "variants", "paint", "skipped")})
