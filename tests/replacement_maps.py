"""Check a replacement ZIP or staged ZL.StockRockport folder against its .zlworld."""
import argparse
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from PIL import Image


def name_hash(name):
    value = 0xffffffff
    for c in name.encode("ascii"):
        value = (value * 33 + c) & 0xffffffff
    return value


def chunks(data, start=0, end=None):
    if end is None:
        end = len(data)
    while start < end:
        kind, size = struct.unpack_from("<II", data, start)
        start += 8
        assert start + size <= end
        if kind & 0x80000000:
            yield from chunks(data, start, start + size)
        elif kind:
            yield kind, data[(start + 127) & ~127 if kind == 0x33320002 else start:start + size]
        start += size


def read_atlas(data):
    bank = dict(chunks(data))
    hashes = [key for key, _ in struct.iter_unpack("<II", bank[0x33310002])]
    assert len(hashes) == 65 and hashes == sorted(set(hashes))
    descriptors, formats, pixels = (bank[key] for key in (0x33310004, 0x33310005, 0x33320002))
    assert len(descriptors) == 124 * 65 and len(formats) == 32 * 65
    layers = {}
    used = 0
    for i, key in enumerate(hashes):
        desc = descriptors[124 * i:124 * (i + 1)]
        name = desc[12:36].split(b"\0")[0].decode("ascii")
        assert key == name_hash(name) == struct.unpack_from("<I", desc, 36)[0]
        assert formats[32 * i + 20:32 * i + 24] == b"DXT5"
        offset, _, length = struct.unpack_from("<III", desc, 48)
        width, height = struct.unpack_from("<HH", desc, 68)
        assert width == height == (2048 if name == "ZL_WORLD_MAP" else 256)
        assert offset == used and length == width * width and desc[78] == 1
        layers[name] = pixels[offset:offset + length]
        used += length
    assert used == len(pixels)
    # Each compressed 4x4 block is 16 bytes. Reading horizontal stripes
    # independently catches wrong tile order, duplicate tiles and seam shifts.
    radar = b"".join(layers[f"ZL_RADAR_{8*y+x}"][1024*r:1024*(r+1)]
                     for y in range(8) for r in range(64) for x in range(8))
    assert radar == layers["ZL_WORLD_MAP"]
    header = bytearray(128)
    struct.pack_into("<4s7I", header, 0, b"DDS ", 124, 0x81007, 2048, 2048, 2048**2, 0, 1)
    struct.pack_into("<2I4s", header, 76, 32, 4, b"DXT5")
    struct.pack_into("<I", header, 108, 0x1000)
    return Image.open(BytesIO(header + radar)).convert("RGB")


def check(project, package, preview):
    with ZipFile(project) as source:
        drafts = json.loads(source.read("scene.json"))["carpDrafts"]
    names = ["mount.json", "map-coordinates.json", "map-textures.bin"]
    if package.is_dir():
        mount, receipt, textures = ((package / f).read_bytes() for f in names)
    else:
        with ZipFile(package) as game:
            mount, receipt, textures = (game.read("ZL.StockRockport/" + f) for f in names)
    receipt = json.loads(receipt)
    assert receipt["textureSha256"] == sha256(textures).hexdigest()
    assert receipt["buildId"] == json.loads(mount)["buildId"]
    assert receipt["radarTiles"] == 64 and receipt["roads"] == len(drafts)
    image = read_atlas(textures)
    pixels = image.load()
    assert image.getextrema()[0][0] == 0
    c = receipt["calibration"]
    for road in drafts:
        a, b, u, v = (road[key] for key in ("a", "b", "c1", "c2"))
        for i in range(33):
            t = i/32
            s = 1-t
            x, z = ((s**3*a[j] + 3*s*s*t*u[j] + 3*s*t*t*v[j] + t**3*b[j])
                    if road["flags"] & 256 else s*a[j] + t*b[j] for j in (0, 2))
            px = int((x-c["left"])*2048/c["width"])
            py = int((1-(-z-c["bottom"])/c["width"])*2048)
            assert 0 <= px < 2048 and 0 <= py < 2048 and pixels[px, py][0] > 0, (road["id"], x, z)
    if preview:
        image.save(preview)
    return dict(verifiedTiles=64, verifiedCurveSamples=len(drafts)*33, **receipt)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("package", type=Path)
    parser.add_argument("--preview", type=Path)
    print(json.dumps(check(**vars(parser.parse_args())), indent=2))
