"""Convert selected Carbon texture fallbacks into independent MW mip chains."""

from hashlib import sha256
from io import BytesIO
import json
import struct

from preflight import CATALOG


TEXTURE_FIELDS = (
    "hash", "Name", "TypeHash", "Width", "Height", "MipMapCount", "AlphaUsageType",
    "AlphaBlendType", "RenderFlags", "TilableUV", "ScrollType", "ScrollTimeStep",
    "ScrollSpeedS", "ScrollSpeedT", "OffsetS", "OffsetT", "ScaleS", "ScaleT",
)
MAX_DDS = 32 * 1024**2
FALLBACKS = {key: (role, digest)
             for role, bank in CATALOG["carbonTextureBanks"].items()
             for key, digest in bank["textures"].items()}


def dds_header(width, height, mips):
    header = bytearray(128)
    header[:4] = b"DDS "
    flags = 0x100F | (0x20000 if mips > 1 else 0)
    struct.pack_into("<7I", header, 4, 124, flags, height, width, 4*width, 0, mips)
    struct.pack_into("<8I", header, 76, 32, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000)
    struct.pack_into("<I", header, 108, 0x401008 if mips > 1 else 0x1000)
    return bytes(header)


def expand_mips(data, metadata):
    from PIL import Image

    width, height, mips = (metadata[key] for key in ("Width", "Height", "MipMapCount"))
    if not 0 < width <= 4096 or not 0 < height <= 4096 or not 0 < mips <= 13 or data[:4] != b"DDS ":
        raise ValueError("Carbon texture dimensions")
    fmt = data[84:88]
    packed_strides = {b"DXT1": 8, b"DXT3": 16, b"DXT5": 16}
    if fmt not in packed_strides and fmt != bytes(4):
        raise ValueError("Carbon texture encoding")
    output = bytearray(dds_header(width, height, mips))
    offset = 128
    for level in range(mips):
        w, h = max(1, width >> level), max(1, height >> level)
        if fmt == bytes(4):
            length = w*h*4
        else:
            length = ((w+3)//4)*((h+3)//4)*packed_strides[fmt]
        if offset + length > len(data):
            raise ValueError("Carbon mip is truncated")
        header = bytearray(data[:128])
        struct.pack_into("<5I", header, 12, h, w, length if fmt != bytes(4) else 4*w, 0, 1)
        with Image.open(BytesIO(header + data[offset:offset+length])) as image:
            pixels = image.convert("RGBA").tobytes("raw", "BGRA")
        output.extend(pixels)
        offset += length
    if len(data) - offset >= 16 or len(output) > MAX_DDS:
        raise ValueError("Unexpected Carbon mip extent")
    return bytes(output)


def pack_textures(bank, destination, keys):
    records = {}
    destination.mkdir()
    for key in sorted(keys):
        row = bank.entries[key]
        raw = bytes(bank.get(key))
        source_sha = sha256(raw).hexdigest()
        metadata = row["metadata"]["texture"]
        if key in FALLBACKS and source_sha != FALLBACKS[key][1]:
            raise ValueError(f"Carbon texture original differs: {key}")
        data = expand_mips(raw, metadata)
        texture = {field: metadata[field] for field in TEXTURE_FIELDS}
        texture.update(Format=21, compression=0x20)
        records[key] = {"bytes": len(data), "sha256": sha256(data).hexdigest(),
                        "sourceSha256": source_sha, "texture": texture}
        (destination / (key + ".dds")).write_bytes(data)
    (destination / "manifest.json").write_text(json.dumps({"schema": 1, "owner": "Carbon",
                                                            "textures": records}), encoding="utf-8")


def read_textures(directory, *, fallbacks):
    manifest = json.loads((directory / "manifest.json").read_bytes())
    rows = manifest["textures"]
    if manifest["schema"] != 1 or manifest["owner"] != "Carbon" or not 0 < len(rows) <= 128:
        raise ValueError("Unsupported Carbon texture pack")
    if fallbacks and rows.keys() != FALLBACKS.keys():
        raise ValueError("Carbon fallback texture closure differs")
    for key, row in sorted(rows.items()):
        if len(key) != 8 or any(c not in "0123456789abcdef" for c in key):
            raise ValueError("Invalid Carbon texture identity")
        texture = row["texture"]
        width, height, mips = (texture[k] for k in ("Width", "Height", "MipMapCount"))
        expected = 128 + sum(4*max(1,width>>i)*max(1,height>>i) for i in range(mips)) if 0 < mips <= 13 else 0
        if not 0 < width <= 4096 or not 0 < height <= 4096 or not 128 < expected <= MAX_DDS:
            raise ValueError("Invalid converted Carbon texture size")
        with (directory / (key + ".dds")).open("rb") as stream:
            data = stream.read(expected + 1)
        if (len(data) != expected or row["bytes"] != expected or sha256(data).hexdigest() != row["sha256"]
                or data[:128] != dds_header(width, height, mips) or texture["hash"] != key
                or texture["Format"] != 21 or set(texture) != {*TEXTURE_FIELDS,"Format","compression"}
                or (fallbacks and row["sourceSha256"] != FALLBACKS[key][1])):
            raise ValueError(f"Converted Carbon texture identity differs: {key}")
        role = "converted-carbon-" + (FALLBACKS[key][0] if fallbacks else "ambient")
        yield key, data, {"texture": texture, "origin": {"role": role, "offset": 0},
                          "sourceCarbonDdsSha256": row["sourceSha256"]}


def stage_textures(directory, root, *, fallbacks, existing=()):
    """Join converted pixels to the verified local IR or create an ambient supplement."""
    index = root / ("textures-verified.jsonl" if fallbacks else "textures.jsonl")
    pixels = root / "textures.sourceir"
    selected = [(key, data, meta) for key, data, meta in read_textures(directory, fallbacks=fallbacks)
                if key not in existing]
    with index.open("a" if fallbacks else "x", encoding="utf-8") as rows, pixels.open("ab" if fallbacks else "xb") as stream:
        for key, data, meta in selected:
            stream.write(bytes((-stream.tell()) % 64))
            row = {"key": key, "offset": stream.tell(), "bytes": len(data), "sha256": sha256(data).hexdigest(),
                   "metadata": meta}
            stream.write(data)
            rows.write(json.dumps(row, separators=(",", ":")) + "\n")
    return [key for key, _, _ in selected]
