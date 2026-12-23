"""Playback data from UC ambient nodes, light faces and animated texture packs."""
from collections import defaultdict
import struct
import zlib

import numpy as np

from source_ir import chunks


def compile_motions(systems, gpu, materials, translation, rotation, sections):
    variants = defaultdict(list)
    for key in gpu.rows:
        variants[int(key.split("/")[0], 16)].append(key)
    poses, nodes, models = set(), [], {}
    for key, row in systems.entries.items():
        origin = row["metadata"]["origin"]
        if origin["chunk"] != "00037250":
            continue
        payload = systems.get(key)[(-(origin["offset"] + 8)) % 16:]
        if len(payload) != 136 or struct.unpack_from("<b", payload, 68)[0] != -1:
            raise ValueError("UC ambient node layout")
        flags, section = struct.unpack_from("<HH", payload, 124)
        if sections is not None and section not in sections:
            continue
        matrix = np.frombuffer(payload[:64], "<f4").reshape(4, 4).copy()
        lods = struct.unpack_from("<4I", payload, 72)
        model = next((variants[h][0] for h in lods if h in variants), None)
        if model is None or flags not in (2, 3, 4) or not np.isfinite(matrix).all():
            raise ValueError("UC ambient model or playback flags")
        model_hash = int(model.split("/")[0], 16)
        poses.add((section, model_hash, matrix[3, :3].tobytes()))
        if rotation is not None:
            matrix[:, :3] = matrix[:, :3] @ rotation.T
        matrix[3, :3] += translation
        speed = struct.unpack_from("<3f", payload, 96)
        limits = struct.unpack_from("<3f", payload, 108)
        # UC stores the swing limit in the last component for banners and
        # dock loaders. W2C's procedural node takes a single amplitude.
        amplitude = max(abs(v) for v in limits)
        nodes.append(struct.pack("<5I4f", model_hash, section + 32768, 0, 0, 16,
                                 *speed, amplitude) + matrix.tobytes())
        if model_hash in models:
            continue
        models[model_hash] = motion_model(gpu,model,materials)
    return poses, models, struct.pack("<II", 0x31444d57, len(nodes)) + b"".join(nodes)


def frame_sequences(path, materials):
    offsets = set()
    for row in materials.textures.entries.values():
        meta = row["metadata"]
        if meta["origin"]["path"] == "TRACKS/STREAML8R_MW2.BUN" and "ANIM001" in meta["texture"]["Name"]:
            offsets.add(meta["origin"]["offset"])
    def visit(data, start, end):
        children = list(chunks(data, start, end))
        for i, (tag, _, a, b) in enumerate(children):
            if tag & 0x80000000:
                yield from visit(data, a, b)
            elif tag == 0x33312001:
                if b-a != 44 or i+1 == len(children):
                    raise ValueError("UC texture animation header")
                frames, fps, clock, _ = struct.unpack_from("<4B", data, a+28)
                next_tag, _, fa, fb = children[i+1]
                if next_tag != 0x33312002 or fb-fa != 12*frames or not fps or clock > 1:
                    raise ValueError("UC texture animation frame table")
                yield fps, clock, tuple(struct.unpack_from("<I",data,p)[0] for p in range(fa,fb,12))
    groups = set()
    with path.open("rb") as stream:
        for offset in sorted(offsets):
            stream.seek(offset)
            tag, size = struct.unpack("<II", stream.read(8))
            if tag != 0xb3300000 or size > 64*1024**2:
                raise ValueError("UC animated texture pack")
            groups.update(visit(stream.read(size), 0, size))
    return sorted(groups)


def signal_faces(vertices, indices, atlas):
    # Locate the three lens centres on the original model from its texture
    # coordinates. An intersection may contain several heads in a single mesh.
    xyz = vertices[:, :3].view("<f4")
    uv = vertices[:, 7:9].view("<f4")
    pixels, size = (([36,110,184], 36), 256) if atlas == "OBJ_TRAFFICLIGHT_01_D" else (([22,55,89],22),128)
    result = {}
    for tri in indices.reshape(-1,3):
        p = uv[tri]
        basis = (p[1:]-p[0]).T
        if abs(np.linalg.det(basis)) < 1.e-7:
            continue
        points = xyz[tri]
        normal = np.cross(points[1]-points[0], points[2]-points[0])
        length = np.linalg.norm(normal)
        if length < 1.e-5 or abs(normal[2]) > .75*length:
            continue
        normal /= length
        for color, x in enumerate(pixels[0]):
            weights = np.linalg.solve(basis, np.array([x,pixels[1]])/size - p[0])
            if min(weights) >= -.001 and sum(weights) <= 1.001:
                center = points[0] + weights @ (points[1:]-points[0])
                result[color,*np.round(center,2)] = (color,center,normal)
    return list(result.values())


def motion_model(gpu, model, materials):
    gpu.get(model)  # Verify the source payload digest before remapping it.
    row = gpu.rows[model]
    data = bytearray(gpu.data[row["offset"]:row["offset"] + row["bytes"]])
    count, = struct.unpack_from("<I", data, 20)
    for i in range(count):
        at = 256 + 96 * i
        effect, = struct.unpack_from("<I", data, at + 8)
        texture, = struct.unpack_from("<I", data, at + 16)
        struct.pack_into("<I", data, at + 16, materials.register(texture, effect) or 0)
    struct.pack_into("<II", data, 232, zlib.crc32(data[256:]), 0)
    struct.pack_into("<I", data, 236, zlib.crc32(data[:256]))
    return data
