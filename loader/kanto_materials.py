"""Connect the KANTO MapNG material catalogue to MW's effective material bank.

Keep the block-compressed source mip chains. In particular, the 4K albedo
atlases fit the 16 MiB per-entry limit without a resize or an RGBA expansion.
"""
import json
import struct
from pathlib import Path
from zipfile import ZipFile


# Private bits outside the original byte and the existing UC / Bayview flags.
KANTO = 0x10000000
ROAD = 0x08000000
WATER = 0x04000000
LOOKDEV = 0x02000000
PACKED_ROUGHNESS = 0x01000000
ROAD_NAMES = frozenset(("alley", "asphalt", "lane", "lines", "lot", "stall",
                        "crosswalk", "lanemark", "lanemark2", "zebra"))
BC1, BC3 = 0x31545844, 0x35545844


def _texture(dds, alpha, expected):
    if (len(dds) < 128 or len(dds) > 16 << 20 or dds[:4] != b"DDS " or
            struct.unpack_from("<I", dds, 4)[0] != 124 or
            struct.unpack_from("<I", dds, 76)[0] != 32 or
            not struct.unpack_from("<I", dds, 80)[0] & 4 or
            struct.unpack_from("<I", dds, 84)[0] != expected or
            struct.unpack_from("<I", dds, 112)[0] != 0):
        raise ValueError("Invalid KANTO 2D DDS or unexpected BC format")
    h, w, _, depth, levels = struct.unpack_from("<5I", dds, 12)
    if not (0 < min(w, h) and max(w, h) <= 4096 and depth <= 1 and
            levels == max(w, h).bit_length()):
        raise ValueError("KANTO DDS needs a complete mip chain")
    blocks = sum(((max(1, w >> i) + 3) // 4) * ((max(1, h >> i) + 3) // 4)
                 for i in range(levels))
    if len(dds) != 128 + blocks * (8 if expected == BC1 else 16):
        raise ValueError("KANTO DDS mip size mismatch")
    return struct.pack("<5I", w, h, expected, alpha, levels) + dds[128:]


class KantoMaterials:
    """One instance per compilation. No names from the ZIP are extracted."""

    def __init__(self, zip_path):
        self.path = Path(zip_path)
        with ZipFile(self.path) as archive:
            files = archive.namelist()
            entries = [p for p in files if p == "data/materials.json" or p.endswith("/data/materials.json")]
            if len(entries) != 1 or len(set(files)) != len(files):
                raise ValueError("Ambiguous KANTO material catalogue")
            self.root = entries[0][:-len("data/materials.json")]
            if archive.getinfo(entries[0]).file_size > 1 << 20:
                raise ValueError("Oversized KANTO material catalogue")
            rows = json.loads(archive.read(entries[0]))
            self.materials = {m["material"]: m for m in rows}
            if not rows or len(rows) != len(self.materials):
                raise ValueError("Invalid KANTO material names")
        self._used = {}
        self._links = {}
        self._maps = {}

    def has(self, name):
        return name in self.materials

    def _read(self, archive, mat, channel):
        filename = self.root + mat[channel]
        if archive.getinfo(filename).file_size > 16 << 20:
            raise ValueError(f"Oversized KANTO texture {filename}")
        cutout = channel == "texture" and mat["alpha"] == "test"
        fmt = BC3 if cutout or channel == "normal" else BC1
        return _texture(archive.read(filename), int(cutout), fmt)

    def raw(self, name):
        with ZipFile(self.path) as archive:
            return self._read(archive, self.materials[name], "texture")

    def register(self, name, register_texture):
        if name in self._used:
            return self._used[name]
        mat = self.materials[name]
        if (mat["wrap"] != "repeat" or mat["alpha"] not in ("opaque", "test") or
                (mat["alpha"] == "test" and mat["alphaRef"] != 107)):
            raise ValueError(f"Unsupported KANTO sampler or alpha mode for {name}")
        flags = KANTO | 1 | (2 if mat["doubleSided"] else 0)
        if name in ROAD_NAMES:
            flags |= ROAD
        if name == "water":
            flags |= WATER
        if mat.get("lookdev"):
            flags |= LOOKDEV
        if mat.get("roughnessInNormal"):
            if "normal" not in mat:
                raise ValueError(f"Missing packed KANTO roughness for {name}")
            flags |= PACKED_ROUGHNESS
        with ZipFile(self.path) as archive:
            def add(channel):
                if channel not in mat:
                    return 0
                # Several landmark variants share the same three texture files.
                key = (channel, mat[channel], flags if channel == "texture" else 0)
                if key not in self._maps:
                    raw = self._read(archive, mat, channel)
                    identity = f"kanto/{key[0]}/{key[1]}/{key[2]:08x}".encode()
                    alias = register_texture(identity, raw, tile=3, flags=key[2])
                    self._maps[key] = (alias, len(raw) + 108)
                return self._maps[key][0]
            alias = add("texture")
            links = (add("normal"), add("nightEmissive"))
        if self._links.setdefault(alias, links) != links:
            raise ValueError(f"Conflicting KANTO texture channels for {name}")
        self._used[name] = alias
        return alias

    def apply(self, bank):
        if bank[:8] != b"W2MATB1\0" or struct.unpack_from("<I", bank, 20)[0] != 88:
            raise ValueError("Unexpected MW material bank layout")
        offsets = {struct.unpack_from("<I", bank, i)[0]: i for i in
                   range(128, 128 + 88 * struct.unpack_from("<I", bank, 12)[0], 88)}
        result = bytearray(bank)
        for alias, (normal, night) in self._links.items():
            at = offsets[alias]
            if (struct.unpack_from("<I", bank, at + 20)[0] or
                    not struct.unpack_from("<I", bank, at + 12)[0] & KANTO or
                    any(k and k not in offsets for k in (normal, night))):
                raise ValueError("Unexpected KANTO material state or missing texture")
            # With scroll == 0, the signed step slot is unused. Store the normal
            # texture key there as raw bits, scoped to the KANTO flag. The mask
            # slot remains a conventional optional night texture dependency.
            struct.pack_into("<I", result, at + 24, normal)
            struct.pack_into("<I", result, at + 52, night)
            struct.pack_into("<f", result, at + 68, 1.0 if night else 0.0)
        return bytes(result)

    def report(self):
        return dict(materials=len(self._used),
                    unused=sorted(self.materials.keys() - self._used.keys()),
                    uniqueTextures={k: sum(key[0] == k for key in self._maps)
                                    for k in ("texture", "normal", "nightEmissive")},
                    cutouts=sum(self.materials[m]["alpha"] == "test" for m in self._used),
                    ddsBytes=sum(size for _, size in self._maps.values()))
