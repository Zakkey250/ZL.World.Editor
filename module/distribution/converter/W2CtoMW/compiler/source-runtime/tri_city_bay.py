"""Build a Tri-City Bay static-world preview from independently validated UC IR."""

import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
from io import BytesIO
from functools import lru_cache
import re
import struct
import subprocess
import sys

import numpy as np

from bundle import Reader, Slice, Writer, canonical
from tri_city_scenery import grass_bc3_alpha, read_scenery
from calculate_port import read_graph
from terrain_compile import Container, GPU, scene, write_cpu
from tri_city_motion import compile_motions, frame_sequences, motion_model


PROJECT = Path(__file__).resolve().parents[2]
REPACKER = (Path(__file__).with_name("bin") if getattr(sys, "frozen", False)
            else PROJECT / "compiler/native/bin") / "W2CMWv2Repack.exe"
EFFECTS = PROJECT / "compiler/source-world/vendor/Common/Geometry/UndercoverEffectId.cs"
SECTION_OFFSET = 32768
SHADER_CUTOUT = {"mw2_branches", "mw2_fol_alwaysfacing", "mw2_foliage", "mw2_foliage_lod",
                 "mw2_scrub", "mw2_scrub_lod"}
SHADER_OVER = {"mw2_glass_no_n", "mw2_glass_refl", "mw2_diffuse_spec_salpha",
               "mw2_road_overlay", "mw2_road_refl_overlay", "mw2_dirt_overlay",
               "mw2_rock_overlay", "worldbonetransparency"}
SHADER_UNLIT = {"mw2_illuminated", "mw2_tunnel_illum", "mw2_diffuse_spec_illum"}
SHADER_SPECIAL = {"shadowmesh", "mw2_sky", "mw2_pano"}
ROAD_SURFACES = {"mw2_road", "mw2_road_lite", "mw2_road_refl", "mw2_road_refl_lite", "mw2_road_refl_tile", "mw2_road_tile", "mw2_tunnel_road"}


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def effect_names():
    names = EFFECTS.read_text(encoding="utf-8").split("{", 1)[1].split("}", 1)[0]
    return re.findall(r"\b\w+\b", names)


def road_world(path):
    nodes, edges, stats = read_graph(path.read_bytes())
    return nodes[:, [2, 0, 1]] * [1, -1, 1], edges, stats


def yaw_matrix(degrees):
    angle = np.radians(degrees)
    sin, cos = np.sin(angle), np.cos(angle)
    return np.array([[cos, -sin, 0.], [sin, cos, 0.], [0., 0., 1.]])


def place_points(values, placement):
    return values @ yaw_matrix(placement.get("yawDegrees", 0.)).T + placement["translation"]


def frs_bridge(project, base_id, master, bounds_by_section, roads, edges):
    data = project.read_bytes()
    magic, version, count = struct.unpack_from("<4sII", data)
    if magic != b"FRSW" or version != 1 or count > 64:
        raise ValueError("Unsupported FRS world project")
    offset = 12
    entries = {}
    for _ in range(count):
        size, = struct.unpack_from("<I", data, offset)
        offset += 4
        name = data[offset:offset + size].decode("utf-8")
        offset += size
        size, = struct.unpack_from("<Q", data, offset)
        offset += 8
        stop = offset + size
        if stop > len(data) or name in entries:
            raise ValueError("Invalid FRS world project entry")
        entries[name] = data[offset:stop]
        offset = stop
    if offset != len(data):
        raise ValueError("FRS world project trailing bytes")
    identity = f"w2c-{base_id}-{digest(master)}"
    edits = json.loads(entries["models/w2c-mesh-edits.json"])
    if entries["w2c/identity"].decode("ascii") != identity or edits["world"] != identity:
        raise ValueError("FRS project belongs to a different W2C world or road master")
    removals = Counter(row["id"][0] for row in edits["faces"] if row["remove"])
    if not removals or set(removals) - bounds_by_section.keys():
        raise ValueError("FRS world project section identity")
    degree = np.bincount(edges.ravel(), minlength=len(roads))
    # The bridge is the southbound dead end within the edited landscape.
    candidates = []
    for node in np.flatnonzero(degree == 1):
        edge = next(edge for edge in edges if node in edge)
        neighbor = int(edge[edge != node][0])
        coord = roads[node]
        direction = coord - roads[neighbor]
        heading = direction[:2] / np.linalg.norm(direction[:2])
        coverage = [i for i in removals if np.all(np.array(bounds_by_section[i][:3]) <= coord) and
                    np.all(coord <= np.array(bounds_by_section[i][3:]))]
        if coverage and heading[1] < -0.95:
            candidates.append((coord[1], int(node), neighbor, heading, sorted(coverage)))
    if not candidates:
        raise ValueError("Southbound W2C bridge endpoint is absent")
    _, node, neighbor, heading, coverage = min(candidates, key=lambda item: item[0])
    return dict(projectSha256=hashlib.sha256(data).hexdigest(), identity=identity,
                removedFaces=sum(removals.values()), affectedSections=sorted(removals),
                bridgeNode=node, approachNode=neighbor, bridgePosition=roads[node].tolist(),
                outboundHeading=heading.tolist(), coveringSections=coverage)


def dds(data, texture):
    width, height, mips = texture["Width"], texture["Height"], texture["MipMapCount"]
    if bytes(data[:4]) != b"DDS " or struct.unpack_from("<I", data, 4)[0] != 124:
        raise ValueError("UC DDS header")
    if struct.unpack_from("<2I", data, 12) != (height, width) or not 1 <= mips <= 16:
        raise ValueError("UC DDS dimensions")
    if texture["Format"] == 21:
        sizes = [max(1, width >> i) * max(1, height >> i) * 4 for i in range(mips)]
    else:
        code = struct.pack("<I", texture["Format"])
        block_bytes = {b"DXT1": 8, b"DXT3": 16, b"DXT5": 16}.get(code)
        if block_bytes is None or bytes(data[84:88]) != code:
            raise ValueError(f"UC DDS FourCC {code!r}")
        sizes = [((max(1, width >> i) + 3) // 4) * ((max(1, height >> i) + 3) // 4)
                 * block_bytes for i in range(mips)]
    required = 128 + sum(sizes)
    if len(data) < required:
        raise ValueError(f"Truncated UC DDS mip chain: {texture['Name']}")
    return required


def opaque_dds_mips(data, texture):
    """Check every sampled mip, including valid texels in partial BC blocks."""
    from PIL import Image
    end = dds(data, texture)
    header = bytearray(data[:128])
    w, h = texture["Width"], texture["Height"]
    kind = bytes(header[84:88])
    offset = 128
    for _ in range(texture["MipMapCount"]):
        if texture["Format"] == 21:
            size = w * h * 4
        else:
            size = ((w+3)//4) * ((h+3)//4) * (8 if kind == b"DXT1" else 16)
        struct.pack_into("<3I", header, 12, h, w, w*4 if texture["Format"] == 21 else size)
        struct.pack_into("<I", header, 28, 1)
        mip = Image.open(BytesIO(bytes(header) + bytes(data[offset:offset+size])))
        if mip.convert("RGBA").getchannel("A").getextrema() != (255, 255):
            return False
        offset += size
        w, h = max(1, w//2), max(1, h//2)
    return offset == end


class Materials:
    def __init__(self, textures, occupied):
        self.textures = textures
        self.occupied = occupied
        self.names = effect_names()
        self.selected = {}
        self.ids = {}
        self.states = {}
        self.effects = Counter()
        self.effects_by_texture = defaultdict(set)
        self.opaque_glass = set()
        self.water_scroll = {}
        self.sequences = []
        self.missing = Counter()
        for key, row in textures.entries.items():
            texture = row["metadata"]["texture"]
            dds(textures.get(key), texture)
            if row["metadata"]["origin"]["path"] != "TRACKS/STREAML8R_MW2.BUN":
                continue
            rank = (texture["Width"] * texture["Height"], texture["MipMapCount"], key)
            hash_value = int(texture["hash"], 16)
            if hash_value not in self.selected or rank > self.selected[hash_value][0]:
                self.selected[hash_value] = (rank, key)

    def classify_facades(self, models):
        architectural = {h for h, (_, key) in self.selected.items()
                         if self.textures.entries[key]["metadata"]["texture"]["Name"].startswith("ARC_")}
        glass, transparent = set(), set()
        for key in models.rows:
            for material, vertices, indices in models.get(key)[1]:
                h = material[4]
                if h not in architectural or not len(indices):
                    continue
                if self.names[material[2]] in {"mw2_glass_no_n", "mw2_glass_refl"}:
                    glass.add(h)
                if h not in transparent and np.any(vertices[indices, 6] >> 24 != 255):
                    transparent.add(h)
        for h in glass - transparent:
            key = self.selected[h][1]
            texture = self.textures.entries[key]["metadata"]["texture"]
            if opaque_dds_mips(self.textures.get(key), texture):
                self.opaque_glass.add(h)

    def facade_repeat(self, source_hash, vertices):
        selected = self.selected.get(source_hash)
        if not selected:
            return 0
        texture = self.textures.entries[selected[1]]["metadata"]["texture"]
        if not texture["Name"].startswith("ARC_") or not texture["Name"].endswith("_D"):
            return 0
        uv = vertices[:, 7:9].view("<f4")
        low, high = uv.min(axis=0), uv.max(axis=0)
        # Exclude small atlas gutters and preserve explicit mirrored addressing.
        outside = (low < -0.125) | (high > 1.125)
        tile = texture["TilableUV"]
        return sum(1 << axis for axis in range(2)
                   if outside[axis] and high[axis] > low[axis] and not tile & (5 << axis))

    def register(self, source_hash, effect, layer=None, mask_key=None, repeat=0):
        name = self.names[effect]
        self.effects[name] += 1
        if name in SHADER_SPECIAL:
            return None
        if not source_hash or source_hash not in self.selected:
            if source_hash:
                self.missing[(source_hash, name)] += 1
            return 0
        key = self.selected[source_hash][1]
        texture = self.textures.entries[key]["metadata"]["texture"]
        self.effects_by_texture[source_hash].add(effect)
        usage, blend, flags = texture["AlphaUsageType"], texture["AlphaBlendType"], texture["RenderFlags"]
        if name in {"mw2_matte_alpha", "mw2_diffuse_spec_alpha", "mw2_dif_spec_a_bias"}:
            opacity = self.selected.get((source_hash + ord("O")-ord("D")) & 0xffffffff)
            if texture["Name"].endswith("_D") and opacity and self.textures.entries[opacity[1]]["metadata"]["texture"]["Name"] == texture["Name"][:-1]+"O":
                usage, blend = 1, 0
        if texture["Name"].startswith("SFX_FAKEAO") and usage == 2:
            blend = 1
        if mask_key and mask_key.startswith("opacity:"):
            usage, blend = 1, int(texture["Name"].startswith("ORG_GRASSLONG"))
        if name in ROAD_SURFACES:
            usage, blend = 0, 0
        if name in SHADER_CUTOUT:
            usage, blend = 1, int(texture["Name"].startswith("ORG_GRASSLONG"))
        if name in SHADER_OVER:
            blend = 1
        if (name in {"mw2_glass_no_n", "mw2_glass_refl"} and usage == 0
                and source_hash in self.opaque_glass and not mask_key and not layer):
            blend = 0
        if name in {"diffuse_spec_2sided", "normalmap2sided", "worldbonenocull"}:
            flags |= 2
        if layer:
            usage, blend = (0, 0) if layer == "base" else (2, 1)
        tile = 3 if layer == "base" else texture["TilableUV"] | repeat
        if name in {"mw2_ocean","mw2_tunnel_wall"}:
            usage, blend, tile = 0, 0, 3
        if name == "mw2_ocean":
            flags |= 2
        if texture["Name"] == "TRN_WATERFALLA_01_D":
            tile |= 2
        emission = name in SHADER_UNLIT or texture["Name"].startswith(("SGN_FLASHINGAMBER_ANIM","OBJ_FLASHRED_ANIM"))
        state = (usage, blend, flags, tile)
        identity = (key, state, emission, mask_key)
        if identity not in self.ids:
            raw = canonical(["Tri-City Bay", *identity])
            nonce = 0
            while True:
                new_key, = struct.unpack("<I", hashlib.sha256(raw + struct.pack("<I", nonce)).digest()[:4])
                if new_key and new_key not in self.occupied:
                    break
                nonce += 1
            self.occupied.add(new_key)
            self.ids[identity] = new_key
            self.states[new_key] = state
        result = self.ids[identity]
        if name == "mw2_ocean":
            self.water_scroll[result] = (128, 48)
        elif texture["Name"] == "TRN_WATERFALLA_01_D":
            self.water_scroll[result] = (0, -1024)
        elif name == "mw2_texture_scroll" and not texture["ScrollType"]:
            self.water_scroll[result] = (512, 0)
        return result

    def add_sequences(self, groups):
        for fps, clock, frames in groups:
            effects = set().union(*(self.effects_by_texture.get(h,()) for h in frames))
            for effect in sorted(effects):
                ids = tuple(self.register(h,effect) for h in frames)
                if not all(ids):
                    raise ValueError("Missing UC animation frame")
                sequence = (fps,clock,ids)
                if sequence not in self.sequences:
                    self.sequences.append(sequence)

    def texture_payload(self, key, state, mask_key=None):
        from PIL import Image
        row = self.textures.entries[key]["metadata"]["texture"]
        data = self.textures.get(key)
        name = row["Name"]
        explicit_opacity = bool(mask_key and mask_key.startswith("opacity:"))
        if explicit_opacity:
            opacity_key = mask_key.split(":",1)[1]
            mask = Image.open(BytesIO(self.textures.get(opacity_key))).convert("L")
        elif mask_key:
            # UC road material masks store paint coverage in green (red is also
            # present on unpainted asphalt). Retain original two UV domains.
            mask = Image.open(BytesIO(self.textures.get(mask_key))).convert("RGB").getchannel("G")
        else:
            if state[0] != 1 or not name.endswith("_D"):
                return data[:dds(data, row)]
            opacity = self.selected.get((int(row["hash"],16) + ord("O") - ord("D")) & 0xffffffff)
            if not opacity or self.textures.entries[opacity[1]]["metadata"]["texture"]["Name"] != name[:-1]+"O":
                return data[:dds(data, row)]
            mask = Image.open(BytesIO(self.textures.get(opacity[1]))).convert("L")
        color = Image.open(BytesIO(data)).convert("RGBA")
        mips = row["MipMapCount"]
        if explicit_opacity:
            # UC stores fine blades at up to four times the albedo resolution.
            # Keep the original opacity sampling grid and straight alpha.
            size = tuple(max(i,j) for i,j in zip(color.size,mask.size))
            color = color.resize(size,Image.Resampling.BILINEAR)
            opacity_info = self.textures.entries[opacity_key]["metadata"]["texture"]
            mips = max(mips,opacity_info["MipMapCount"])
        if name.startswith("SGN_NAV") and state[0] == 1:
            # Preserve the original glyph coverage. BC3 can quantise a fine
            # stroke down to a single value across an entire 4x4 block.
            size = tuple(max(i, j) for i, j in zip(color.size, mask.size))
            color = color.resize(size, Image.Resampling.LANCZOS)
            color.putalpha(mask.resize(size, Image.Resampling.LANCZOS))
            header = bytearray(128)
            header[:4] = b"DDS "
            levels = max(size).bit_length()
            struct.pack_into("<7I", header, 4, 124, 0x2100f, size[1], size[0], size[0]*4, 0, levels)
            struct.pack_into("<8I", header, 76, 32, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000)
            struct.pack_into("<I", header, 108, 0x401008)
            result = header
            for level in range(levels):
                # BOX integrates subpixel coverage without the ringing that
                # sharp filters introduce around lettering on distant signs.
                reduced = color.resize(tuple(max(1, side >> level) for side in size), Image.Resampling.BOX)
                result.extend(reduced.tobytes("raw", "BGRA"))
            return bytes(result)
        color.putalpha(mask.resize(color.size, Image.Resampling.LANCZOS))
        result = bytearray()
        for level in range(mips):
            stream = BytesIO()
            color.save(stream, format="DDS", pixel_format="DXT5")
            encoded = stream.getvalue()
            if explicit_opacity and name.startswith("ORG_GRASSLONG"):
                encoded = grass_bc3_alpha(encoded,color)
            result.extend(encoded if not level else encoded[128:])
            color = color.resize(tuple(max(1,v//2) for v in color.size), Image.Resampling.LANCZOS)
        if mips > 1:
            struct.pack_into("<I", result, 28, mips)
            struct.pack_into("<I", result, 8, struct.unpack_from("<I",result,8)[0] | 0x20000)
            struct.pack_into("<I", result, 108, 0x401008)
        return bytes(result)

    def bank(self):
        payload = bytearray(128)
        payload[:8] = b"W2MATB1\0"
        struct.pack_into("<4I", payload, 8, 1, len(self.ids), len(self.sequences), 88)
        struct.pack_into("<4I", payload, 24, 0, 0, 1, 3)
        struct.pack_into("<3f", payload, 76, 1, 1, 1)
        for (key, state, emissive, _), hash_value in sorted(self.ids.items(), key=lambda row: row[1]):
            t = self.textures.entries[key]["metadata"]["texture"]
            payload.extend(struct.pack("<I4I", hash_value, *state))
            scroll = self.water_scroll.get(hash_value)
            payload.extend(struct.pack("<8iI4f3i", 1 if scroll else t["ScrollType"], t["ScrollTimeStep"],
                                       *(scroll or (t["ScrollSpeedS"],t["ScrollSpeedT"])), t["OffsetS"], t["OffsetT"],
                                       t["ScaleS"], t["ScaleT"], 0, 1, 1, 1,
                                       1.0 if emissive else 0.0, int(emissive), int(emissive), 0))
            payload.extend(bytes(4))
        for fps,clock,frames in self.sequences:
            payload.extend(struct.pack("<3I",fps,clock,len(frames)))
            payload.extend(struct.pack(f"<{len(frames)}I",*frames))
        return bytes(payload)


class UndercoverLayers:
    def __init__(self, path, gpu, materials):
        self.bank = Container(path, "channels")
        self.gpu = gpu
        self.materials = materials

    @lru_cache(maxsize=512)
    def model(self, key):
        data = self.bank.get(key)
        position = 4
        channels = []
        for _ in range(struct.unpack_from("<I", data)[0]):
            slots, vertices = struct.unpack_from("<II", data, position)
            position += 8
            hashes = struct.unpack_from(f"<{slots}I", data, position)
            position += 4 * slots
            uv = np.frombuffer(data, "<i2", vertices * 2, position).reshape(-1, 2)
            position += 4 * vertices
            channels.append((hashes, uv))
        if position != len(data):
            raise ValueError("Incorrect UC material channel extent")
        return channels

    @lru_cache(maxsize=128)
    def mask(self, key):
        from PIL import Image
        return np.asarray(Image.open(BytesIO(self.materials.textures.get(key))).convert("L"))

    def resolve(self, key, ci, material, world, repeat=0):
        name = self.materials.names[material[2]]
        if name in SHADER_CUTOUT | {"mw2_constant_alpha_bias"}:
            slots, _ = self.model(key)[material[0]]
            if len(slots)>=2 and slots[0] in self.materials.selected:
                for h in slots[1:]:
                    if h not in self.materials.selected:
                        continue
                    opacity_key = self.materials.selected[h][1]
                    opacity_name = self.materials.textures.entries[opacity_key]["metadata"]["texture"]["Name"]
                    if opacity_name.endswith("_O"):
                        texture = self.materials.register(slots[0],material[2],mask_key="opacity:"+opacity_key, repeat=repeat)
                        if name=="mw2_constant_alpha_bias":
                            world[:,6] = 0xffffffff  # This UC vertex layout has no color channel.
                        return [(texture,world)]
        terrain = name in {"mw2_grass_rock", "mw2_grass_dirt", "mw2_dirt_rock"}
        if name not in ROAD_SURFACES and not terrain:
            return None
        slots, uv = self.model(key)[material[0]]
        if len(slots) < 2 or not len(uv) or slots[1] not in self.materials.selected:
            return None
        base_key = self.materials.selected[slots[1]][1]
        def tex_name(k):
            return self.materials.textures.entries[k]["metadata"]["texture"]["Name"]
        if not tex_name(base_key).endswith("_D"):
            return None
        at = self.gpu.rows[key]["offset"]
        cluster_at, = struct.unpack_from("<Q", self.gpu.data, at + 72)
        source_remap, = struct.unpack_from("<Q", self.gpu.data, at + cluster_at + ci * 96 + 32)
        ids = np.frombuffer(self.gpu.data, "<u4", len(world), at + source_remap)
        base = world.copy()
        base[:, 7:9] = (uv[ids].astype("<f4") * (32.0 / 32767.0)).view("<u4")
        layers = [(self.materials.register(slots[1], material[2], "base"), base)]
        if slots[0] not in self.materials.selected:
            return layers
        first = self.materials.selected[slots[0]][1]
        if terrain:
            second = next((h for h in slots[2:] if h in self.materials.selected
                           and tex_name(self.materials.selected[h][1]).endswith("_D")), None)
            if not second:
                return layers
            # Use the original blend map at its unique landscape UV and tile
            # both ground albedos with the original detail UV.
            blend = self.mask(first)
            coord = np.clip(world[:, 7:9].view("<f4"), 0, 1) * [blend.shape[1]-1, blend.shape[0]-1]
            x, y = np.rint(coord).astype(int).T
            overlay = base.copy()
            overlay[:, 6] = (overlay[:, 6] & 0xffffff) | (blend[y, x].astype("<u4") << 24)
            layers.append((self.materials.register(second, material[2], "overlay"), overlay))
        elif (tex_name(first).endswith("_D") and "TRANSPARENT" not in tex_name(first)
              and len(slots) > 2 and slots[2] in self.materials.selected):
            mask_key = self.materials.selected[slots[2]][1]
            if tex_name(mask_key).endswith("_M"):
                layers.append((self.materials.register(slots[0], material[2], "overlay", mask_key), world))
        return layers


class NoLights:
    def indices(self, _lo, _hi):
        return (0xffffffff,) * 16


def geometry(scenes, models, model_sources, materials, translate, max_pages=None, rotation=None,
             opening=None, layers=None, native_props=(), motion_poses=()):
    variants = defaultdict(list)
    for key in models.rows:
        variants[key.split("/")[0]].append(key)
    for key, row in sorted(scenes.entries.items(), key=lambda pair: pair[1]["metadata"]["SectionNumber"]):
        data = scene(scenes.get(key), info_index_offset=30)
        section = data["section"]
        if not 0 <= section < SECTION_OFFSET:
            raise ValueError(f"UC section outside reserved namespace: {section}")
        if max_pages is not None and section not in max_pages:
            continue
        pieces = []
        failures = []
        counts = Counter()
        for ordinal in range(data["instanceCount"]):
            raw = data["instances"][ordinal * 96:(ordinal + 1) * 96]
            index, = struct.unpack_from("<h", raw, 30)
            info = data["infos"][index * 72:(index + 1) * 72]
            lods = struct.unpack_from("<4I", info, 24)
            flags, = struct.unpack_from("<I", raw, 12)
            name = bytes(info[:24]).split(b"\0")[0].decode("ascii")
            ground_candidate = (flags & 0x3a) == 0x20 and name.upper().startswith(("RD_", "TD_", "TN_"))
            if (section, ordinal) in native_props:
                counts["nativePropPlacements"] += 1
                continue
            if flags & 0x3a and not ground_candidate:
                counts["provisionallyHiddenByFlags"] += 1
                continue
            if opening is not None and (section,ordinal,name) == (2007,0,"XOu_CausewayStreetLight"):
                counts["causewayObstructionsCleared"] += 1
                continue
            selected = next((i for i, h in enumerate(lods) if f"{h:08x}" in variants), None)
            if selected is None:
                failures.append(dict(instance=ordinal, name=name, lods=[f"{h:08x}" for h in lods]))
                continue
            options = variants[f"{lods[selected]:08x}"]
            model = next((candidate for candidate in options if model_sources[candidate]["metadata"]
                          ["origin"]["streamSection"] == section), options[0])
            if (section,lods[selected],bytes(raw[32:44])) in motion_poses:
                counts["animatedPlacements"] += 1
                continue
            counts["ambiguousModelFallback"] += len(options) > 1 and model_sources[model]["metadata"][
                "origin"]["streamSection"] != section
            counts["lowerLodFallback"] += selected > 0
            counts["bakedNativeProp"] += bool(flags & 0x40000000)
            _, clusters = models.get(model)
            if ground_candidate:
                counts["originalGroundPlacements"] += 1
            if name.upper().startswith(("PA_","PAN_","PANO")):
                counts["panoramaPlacements"] += 1
            matrix = np.array([struct.unpack_from("<3f", raw, offset) for offset in (48, 64, 80)])
            position = np.asarray(struct.unpack_from("<3f", raw, 32))
            if rotation is not None:
                matrix = matrix @ rotation.T
                position = position @ rotation.T
            position += translate
            determinant = np.linalg.det(matrix)
            if not np.isfinite(determinant) or abs(determinant) < 1e-10 or not np.isfinite(position).all():
                failures.append(dict(instance=ordinal, name=name, reason="invalid transform"))
                continue
            normal_matrix = np.linalg.inv(matrix).T
            for ci, (material, vertices, indices) in enumerate(clusters):
                if materials.names[material[2]] in SHADER_SPECIAL:
                    continue
                world = vertices.copy()
                if materials.names[material[2]] == "mw2_ocean":
                    world[:,6] = 0xffffffff
                    counts["waterClusters"] += 1
                if materials.names[material[2]]=="mw2_illuminated" and not vertices[:,6].any():
                    world[:,6] = 0xffffffff
                if ground_candidate and materials.names[material[2]] not in ROAD_SURFACES | SHADER_OVER:
                    counts["recoveredGroundClusters"] += 1
                world[:, :3] = np.asarray(vertices[:, :3].view("<f4") @ matrix + position, "<f4").view("<u4")
                normals = vertices[:, 3:6].view("<f4") @ normal_matrix
                lengths = np.linalg.norm(normals, axis=1)
                valid = lengths > 1e-12
                normals[valid] /= lengths[valid, None]
                normals[~valid] = [0, 0, 1]
                world[:, 3:6] = np.asarray(normals, "<f4").view("<u4")
                index_array = indices.astype("<u4")
                if determinant < 0:
                    index_array = index_array.reshape(-1, 3)[:, [0, 2, 1]].ravel()
                if opening is not None and (section,ordinal,name)==(2007,80,"TN_C1_barrier_004_CHOP_"):
                    triangles = index_array.reshape(-1,3)
                    xyz = world[:,:3].view("<f4")[triangles]
                    low,high = opening
                    removed = ((xyz.min(1) < high) & (xyz.max(1) > low)).all(1)
                    counts["causewayBarrierTrianglesCleared"] += int(removed.sum())
                    index_array = triangles[~removed].ravel()
                    if not len(index_array):
                        continue
                repeat = materials.facade_repeat(material[4], vertices)
                if repeat and materials.names[material[2]] != "mw2_tunnel_wall":
                    counts["facadeRepeatClusters"] += 1
                layered = layers.resolve(model, ci, material, world, repeat) if layers else None
                if layered is None:
                    texture = materials.register(material[4], material[2], repeat=repeat)
                    pieces.append((texture, world, index_array))
                else:
                    counts["layeredSourceClusters"] += 1
                    pieces.extend((texture, mesh, index_array) for texture, mesh in layered)
            counts["placements"] += 1
        yield section, pieces, counts, failures


def build(source, gpu, inventory_path, base_world, base_master, output, gap, sections, frs_project,
          placement=None, material_channels=None, asset_root=None):
    inventory = json.loads(inventory_path.read_bytes())
    summary = json.loads((source / "import-summary.json").read_bytes())
    if summary["mode"] != "world" or summary["inventorySha256"] != digest(inventory_path) or summary["decodeErrors"]:
        raise ValueError("Invalid UC world IR provenance")
    base = Reader(base_world)
    try:
        base_id = base.build.hex()
        used = {int(a["metadata"]["sourceTextureHash"], 16)
                for a in base.assets.values() if a["kind"] == 32}
        base_bounds = {a["metadata"]["sourceSection"]: a["metadata"]["bounds"]
                       for a in base.assets.values() if a["kind"] == 21}
    finally:
        base.close()
    w2c_roads, w2c_edges, _ = road_world(base_master)
    root = asset_root or Path(inventory["source"])
    for relative in ("TRACKS/L8R_MW2.BUN", "TRACKS/STREAML8R_MW2.BUN"):
        if digest(root / relative) != inventory["files"][relative]["sha256"]:
            raise ValueError(f"Original UC file changed: {relative}")
    uc_master = root / "TRACKS/L8R_MW2.BUN"
    roads, edges, road_report = road_world(uc_master)
    center_x = lambda values: (values[:, 0].min() + values[:, 0].max()) / 2
    translate = np.array([center_x(w2c_roads) - center_x(roads),
                          w2c_roads[:, 1].min() - gap - roads[:, 1].max(), 0.0])
    anchor = None
    rotation = None
    if frs_project:
        anchor = frs_bridge(frs_project, base_id, base_master, base_bounds, w2c_roads, w2c_edges)
        northern = int(np.argmax(roads[:, 1]))
        bridge = np.array(anchor["bridgePosition"])
        heading = np.array(anchor["outboundHeading"])
        landing_x = bridge[0] + heading[0] * gap / -heading[1]
        translate[:2] = [landing_x - roads[northern, 0], bridge[1] - gap - roads[northern, 1]]
        anchor.update(ucNorthRoadNode=northern, ucNorthRoadPosition=roads[northern].tolist(),
                      placedNorthRoadPosition=(roads[northern] + translate).tolist(),
                      projectEditsApplied=False, roadConnected=False)
    if placement is not None and placement.get("detachedNorth"):
        bridge_node, uc_node = placement["bridgeNode"], placement["ucNode"]
        if uc_node != int(np.argmax(roads[:, 1])) or placement["yawDegrees"] != 0:
            raise ValueError("Detached placement requires the unrotated northern UC road")
        translate = np.asarray(placement["translation"], dtype=float)
        landing = roads[uc_node] + translate
        bridge = w2c_roads[bridge_node]
        if translate[2] != 0 or landing[1] >= bridge[1] or abs(np.linalg.norm(landing[:2]-bridge[:2])-gap) > .01:
            raise ValueError("Detached road clearance or elevation mismatch")
        anchor = dict(bridgeNode=bridge_node, bridgePosition=bridge.tolist(), ucNorthRoadNode=uc_node,
                      placedNorthRoadPosition=landing.tolist(), yawDegrees=0, roadConnected=False)
    elif placement is not None:
        if anchor is None and "bridgePosition" in placement:
            node = placement["bridgeNode"]
            if type(node) is not int or not 0 <= node < len(w2c_roads):
                raise ValueError("Tri-City Bay bridge node is outside the base road graph")
            adjacent = w2c_edges[(w2c_edges == node).any(1)]
            expected = np.asarray(placement["bridgePosition"], dtype=float)
            if (len(adjacent) != 1 or expected.shape != (3,) or not np.isfinite(expected).all()
                    or np.linalg.norm(w2c_roads[node] - expected) > .01):
                raise ValueError("Tri-City Bay bridge anchor differs from the verified W2C route")
            neighbor, = adjacent[0][adjacent[0] != node]
            anchor = dict(bridgeNode=node, approachNode=int(neighbor),
                          bridgePosition=w2c_roads[node].tolist(), roadConnected=False)
        if anchor is None or placement["bridgeNode"] != anchor["bridgeNode"]:
            raise ValueError("The selected UC junction requires the matching W2C bridge project")
        rotation = yaw_matrix(placement["yawDegrees"])
        translate = np.array(placement["translation"], dtype=float)
        join = int(placement["ucNode"])
        target = place_points(roads[join],placement)
        if abs(np.linalg.norm(target[:2]-w2c_roads[anchor["bridgeNode"],:2])-gap) > .1:
            raise ValueError("The offshore join differs from the approved gap")
        anchor.update(ucJoinNode=join, ucJoinPosition=target.tolist(), yawDegrees=placement["yawDegrees"])
    world = dict(schema=1, runtime="TriCityBay", world="L8R_MW2", baseBuildId=base_id,
                 staticPreviewReady=True, runtimeTrialReady=True, gameNativeClosureComplete=False,
                 translation=translate.tolist(), roadGapMeters=gap, sectionOffset=SECTION_OFFSET,
                 trialSections=sorted(sections) if sections is not None else None,
                 bridgeAnchor=anchor)
    if rotation is not None:
        world["yawDegrees"] = placement["yawDegrees"]
    opening = None if placement is None else placement.get("causewayVisualOpening")
    manifest = dict(files={k: v["sha256"] for k, v in inventory["files"].items()},
                    sourceIrSha256=digest(source / "import-summary.json"))
    output.mkdir(parents=True, exist_ok=False)
    textures = Container(source, "textures")
    scenes = Container(source, "scenes")
    model_sources = {r["key"]: r for r in map(json.loads, (source / "models.jsonl").open(encoding="utf-8"))}
    models = GPU(gpu)
    materials = Materials(textures, used)
    materials.classify_facades(models)
    layers = UndercoverLayers(material_channels, models, materials) if material_channels else None
    if layers and any(r["metadata"]["modelDigest"] != model_sources[k]["sha256"] for k,r in layers.bank.entries.items()):
        raise ValueError("UC material channel model fingerprints differ")
    base = Reader(base_world)
    try:
        systems = Container(source,"systems")
        signal_atlases = {h:textures.entries[k]["metadata"]["texture"]["Name"] for h,(_,k) in materials.selected.items()
                          if textures.entries[k]["metadata"]["texture"]["Name"] in {"OBJ_TRAFFICLIGHT_01_D","OBJ_TRAFFICLIGHT_02_D"}}
        zones, lights, native_props, native_payload, unmapped_props, skins, skin_keys = read_scenery(
            systems, scenes, models, materials.names, translate, rotation, base, sections, signal_atlases)
        motion_poses, motion_models, motion_data = compile_motions(systems,models,materials,translate,rotation,sections)
        for model_id,key in skin_keys.items():
            motion_models[model_id] = motion_model(models,key,materials)
    finally:
        base.close()
    counts = Counter()
    issues = {}
    # Register the effective material table before the repacker embeds the bank hash.
    cpu_dir = output / "cpu"
    cpu_dir.mkdir()
    pages = []
    for section, pieces, stats, failures in geometry(scenes, models, model_sources, materials, translate,
                                                     sections, rotation, opening, layers, native_props, motion_poses):
        runtime_section = section + SECTION_OFFSET
        if runtime_section in base_bounds:
            raise ValueError(f"Base W2C section collision: {runtime_section}")
        counts.update(stats)
        if failures:
            issues[section] = failures
        path = cpu_dir / f"{runtime_section}.cpu"
        meta = write_cpu(path, runtime_section, pieces, materials.states, lights)
        if meta:
            meta["ucSourceSection"] = section
            meta["containsPanorama"] = bool(stats["panoramaPlacements"])
            pages.append((path, meta))
        if len(pages) and len(pages) % 100 == 0:
            print(f"Tri-City Bay CPU sections: {len(pages)}", flush=True)
    if not pages:
        raise ValueError("No Tri-City Bay geometry pages")
    materials.add_sequences(frame_sequences(root / "TRACKS/STREAML8R_MW2.BUN",materials))
    bank = materials.bank()
    bank_path = output / "materials.bank"
    bank_path.write_bytes(bank)
    compiler_paths = (Path(__file__), Path(__file__).with_name("tri_city_scenery.py"),Path(__file__).with_name("tri_city_motion.py"), PROJECT / "compiler/source-runtime/terrain_compile.py", REPACKER)
    compiler = hashlib.sha256(canonical({p.name: digest(p) for p in compiler_paths})).hexdigest()
    writer = Writer(output / "World", manifest, compiler, world)
    try:
        writer.add(1, "world-definition", canonical(world), role=3)
        writer.add(11, "effective-materials", bank, role=3)
        writer.add(51, "environment/visibility", canonical(zones))
        writer.add(51, "environment/lights", bytes(lights.light_bytes))
        writer.add(51, "environment/flares", bytes(lights.flare_bytes))
        writer.add(51, "environment/uc-motions", motion_data)
        writer.add(61,"native/uc-prop-visuals",struct.pack("<II",0x31534355,len(skins))+b"".join(skins))
        writer.add(51,"environment/uc-prop-models",struct.pack("<I",len(skin_keys))+b"".join(struct.pack("<I",h) for h in sorted(skin_keys)))
        for model_hash, data in motion_models.items():
            writer.add(22,f"model/{model_hash:08x}",data)
        writer.add(61, "native/uc-prop-placements", native_payload)
        for (key, _state, _emissive, mask_key), new_key in materials.ids.items():
            row = textures.entries[key]
            data = materials.texture_payload(key, _state, mask_key)
            metadata = dict(sourceTextureHash=f"{new_key:08x}", variant=False, ucTexture=key)
            if _state[0] == 1 and row["metadata"]["texture"]["Name"].startswith("SGN_NAV"):
                metadata["signLettering"] = True
            writer.add(32, f"texture/{new_key:08x}", data, metadata)
        for path, meta in pages:
            packed = path.with_suffix(".page")
            result = subprocess.run([str(REPACKER), str(path), str(bank_path), str(packed), "--lz4"],
                                    capture_output=True, text=True, check=True,
                                    timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
            meta.update(json.loads(result.stdout))
            writer.add(21, f"section/{meta['sourceSection']}", Slice(packed, 0, packed.stat().st_size),
                       meta, count=meta["clusters"], stride=40, dependencies=[(3, 11, "effective-materials")])
            packed.unlink()
            path.unlink()
        points = np.asarray(roads + translate if rotation is None else roads @ rotation.T + translate, "<f4")
        links = np.asarray(edges, "<u2")
        road_ir = struct.pack("<8sII", b"TCBROAD1", len(points), len(links)) + points.tobytes() + links.tobytes()
        writer.add(99, "audit/roads", road_ir, road_report)
        build_id = writer.finish()["buildId"]
    finally:
        writer.close()
    cpu_dir.rmdir()
    bank_path.unlink()
    check = Reader(output / "World")
    try:
        for identity in check.assets:
            check.read_id(identity)
    finally:
        check.close()
    report = dict(buildId=build_id, baseBuildId=base_id, pages=len(pages), textureKeys=len(materials.ids),
                  transform=world, roads=road_report, statistics=dict(counts), visibilityZones=len(zones), streetLightEmitters=len(lights.rows), unmappedNativeProps=dict(unmapped_props), unresolvedPlacements=issues,
                  usedShaders=dict(materials.effects), missingTextures=[
                      [f"{h:08x}", shader, count] for (h, shader), count in materials.missing.items()],
                  ambientNodes=len(motion_poses), ambientModels=len(set(motion_models)-set(skin_keys)), nativeVisuals=len(skins), animationGroups=len(materials.sequences),
                  signalLenses=(len(lights.flare_bytes)-8)//36-len(lights.rows),
                  layoutAndPayloadsVerified=True, gameNativeClosureComplete=False)
    (output / "tcb-compat-manifest.json").write_bytes(canonical(report))
    from tri_city_appearance import generate as generate_appearance
    appearance = output / "appearance.bin"
    generate_appearance(source, gpu, output / "World", appearance, output / "tcb-appearance.json")
    (output / "mount.json").write_bytes(canonical(dict(schema=1, baseBuildId=base_id, buildId=build_id,
        appearanceSha256=digest(appearance),
        indexSha256=digest(output / "World/L5RA.w2i"))))
    print(f"Tri-City Bay verification: {len(pages)} pages, {len(materials.ids)} textures, {build_id}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "gpu", "inventory", "base_world", "base_master", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--gap", type=float, default=1500)
    parser.add_argument("--sections", type=int, nargs="+")
    parser.add_argument("--frs-project", type=Path)
    parser.add_argument("--placement", type=Path)
    parser.add_argument("--material-channels", type=Path)
    parser.add_argument("--asset-root", type=Path, help="Local copy of the inventoried UC files")
    args = parser.parse_args()
    if not np.isfinite(args.gap) or args.gap < 0:
        parser.error("gap must be a finite, non-negative number of metres")
    build(args.source, args.gpu, args.inventory, args.base_world, args.base_master, args.output, args.gap,
          set(args.sections) if args.sections is not None else None, args.frs_project,
          json.loads(args.placement.read_bytes()) if args.placement else None, args.material_channels, args.asset_root)
