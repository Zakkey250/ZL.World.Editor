"""Compile an editor .zlassembly into pages, texture assets and MW collision."""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

import numpy as np

# Private MW material bit, outside UG2's byte of authored draw flags.
BAYVIEW_FACADE_LAYER = 0x40000000


def require(condition, message):
    if not condition:
        raise ValueError(message)


def hash_bytes(data):
    return hashlib.sha256(data).hexdigest()


def read_batches(raw, colored=False):
    offset = 4
    count, = struct.unpack_from("<I", raw)
    require(0 < count <= 10000, "Assembly batch count")
    batches = []
    for _ in range(count):
        layer, texture, vertices, indices = struct.unpack_from("<4I", raw, offset)
        offset += 16
        require(0 < vertices <= 4_000_000 and 0 < indices <= 12_000_000 and indices % 3 == 0,
                "Assembly mesh limits")
        stride = 6 if colored else 5
        points = np.frombuffer(raw, "<f4", vertices * stride, offset).reshape(-1, stride)
        if colored:
            color = points.view("<u4")[:, 5]
            channels = [((color >> shift) & 255).astype("<f4") / 255 for shift in (16, 8, 0, 24)]
            points = np.column_stack((points[:, :5], *channels))
        offset += vertices * stride * 4
        faces = np.frombuffer(raw, "<u4", indices, offset).reshape(-1, 3)
        offset += indices * 4
        require(np.isfinite(points).all() and faces.max() < vertices, "Assembly geometry data")
        batches.append((layer, texture, points, faces))
    require(offset == len(raw), "Assembly mesh extent")
    return batches


def to_dds(data):
    width, height, codec, alpha, levels = struct.unpack_from("<5I", data)
    require(0 < width <= 8192 and 0 < height <= 8192 and 0 < levels <= max(width, height).bit_length(),
            "Texture dimensions or mip count")
    block = {0x31545844: 8, 0x33545844: 16, 0x35545844: 16}.get(codec)
    require(block is not None or codec == 0x41424752, "Unsupported source texture codec")
    pitch = ((width + 3) // 4) * block if block else width * 4
    extent = 0
    for level in range(levels):
        w, h = max(1, width >> level), max(1, height >> level)
        extent += ((w + 3) // 4) * ((h + 3) // 4) * block if block else w * h * 4
    require(len(data) >= 20 + extent, "Texture data length")
    pixels = data[20:20 + extent]
    out = bytearray(128)
    out[:4] = b"DDS "
    struct.pack_into("<7I", out, 4, 124, (0xA1007 if block else 0x2100F), height, width,
                     pitch * ((height + 3) // 4) if block else pitch, 0, levels)
    if block:
        struct.pack_into("<3I", out, 76, 32, 4, codec)
    else:
        struct.pack_into("<8I", out, 76, 32, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000)
        pixels = np.frombuffer(pixels, "u1").reshape(-1, 4)[:, [2, 1, 0, 3]].tobytes()
    struct.pack_into("<I", out, 108, 0x401008 if levels > 1 else 0x1000)
    return bytes(out) + pixels, (1 if alpha == 1 else 0, {2: 1, 3: 2}.get(alpha, 0), 3, 3)


def material_bank(textures, scrolls=None, animations=(), emitters=(), night_emissions=None):
    payload = bytearray(128)
    payload[:8] = b"W2MATB1\0"
    struct.pack_into("<8I", payload, 8, 1, len(textures), len(animations), 88, 0, 0, 1, 3)
    struct.pack_into("<3f", payload, 76, 1, 1, 1)
    for key, (_, state) in sorted(textures.items()):
        scroll = (scrolls or {}).get(key)
        uv = [0]*8 if not scroll else [2 if scroll["snap"] else 1, round(scroll["step"]*256),
            round(scroll["u"]*4096), round(scroll["v"]*4096), 0, 0, 0, 0]
        glow = int(key in emitters)
        strength=(night_emissions or {}).get(key,0.)
        payload.extend(struct.pack("<5I8iI4f4i", key, *state, *uv, key if strength and not glow else 0,
                                   1,1,1,glow or strength,glow,glow,glow,0))
    for fps, frames in animations:
        payload.extend(struct.pack("<3I",fps,0,len(frames)))
        payload.extend(struct.pack(f"<{len(frames)}I",*frames))
    return bytes(payload)


def placement(manifest, batches):
    offset = np.asarray(manifest["position"], dtype=float)
    angles = np.asarray(manifest["angles"], dtype=float)
    scale = float(manifest["scale"])
    require(manifest["schema"] == 1 and offset.shape == angles.shape == (3,) and
            np.isfinite(np.r_[offset, angles, scale]).all() and 0 < scale <= 50, "Assembly placement")
    if "pivot" in manifest:
        pivot = np.asarray(manifest["pivot"], dtype=float)
        require(pivot.shape == (3,) and np.isfinite(pivot).all(), "World placement pivot")
    else:
        bounds = np.array([(v[:, :3].min(axis=0), v[:, :3].max(axis=0)) for _, _, v, _ in batches])
        lo, hi = bounds[:, 0].min(axis=0), bounds[:, 1].max(axis=0)
        pivot = (lo + hi) * .5
        pivot[1] = lo[1]
    a, b, c = np.cos(angles)
    s, t, u = np.sin(angles)
    rx = np.array([[1, 0, 0], [0, a, -s], [0, s, a]])
    ry = np.array([[b, 0, t], [0, 1, 0], [-t, 0, b]])
    rz = np.array([[c, -u, 0], [u, c, 0], [0, 0, 1]])
    conversion = np.array([[1, 0, 0], [0, 0, -1], [0, 1, 0]])
    transform = (conversion @ ry @ rx @ rz).T * scale
    origin = conversion @ offset
    return lambda vertices: np.asarray((vertices - pivot) @ transform + origin, dtype="<f4")


def bayview_render_faces(batches, ids, materials, animated=()):
    """Keep authored front/back artwork while resolving coincident render faces per UG2 section."""
    sections = defaultdict(list)
    for section, key, vertices, faces in batches:
        sections[section].append((key, vertices, faces))
    result = []
    removed = sided = 0
    for section, rows in sections.items():
        positions, orders = [], []
        masks = [np.zeros(len(f), dtype="u1") for _, _, f in rows]
        ends = np.cumsum([len(f) for _, _, f in rows])
        for _, vertices, faces in rows:
            xyz = np.rint(vertices[faces, :3] * 1000).astype("<i4")
            order = np.lexsort((xyz[:, :, 2], xyz[:, :, 1], xyz[:, :, 0]), axis=1)
            orders.append(order)
            positions.append(np.take_along_axis(xyz, order[:, :, None], axis=1))
        packed = np.concatenate(positions).reshape(-1, 9).view("V36").ravel()
        rank = np.argsort(packed, kind="stable")
        equal = packed[rank[1:]] == packed[rank[:-1]]
        starts = np.flatnonzero(equal & ~np.r_[False, equal[:-1]])
        stops = np.flatnonzero(equal & ~np.r_[equal[1:], False]) + 2
        for start, stop in zip(starts, stops):
            seen = set()
            sides = [[], []]
            for ix in rank[start:stop]:
                row = ends.searchsorted(ix, side="right")
                face = ix - (ends[row-1] if row else 0)
                key, vertices, faces = rows[row]
                order = orders[row][face]
                a, b, c = map(int, order)
                side = ((a>b) + (a>c) + (b>c)) % 2
                corners = vertices[faces[face][order]]
                if np.any(np.all(corners[1:, :3] == corners[:-1, :3], axis=1)):
                    continue
                state = materials[ids.get(key, ids[0])][1]
                # Additive sprites may deliberately accumulate at one position.
                if state[1] or ids.get(key) in animated:
                    continue
                identity = (key, side, corners.tobytes())
                if identity in seen:
                    masks[row][face] = 1
                    removed += 1
                    continue
                seen.add(identity)
                if state[0] == 0 and key in ids:
                    sides[side].append((row, face))
            if all(sides):
                for row, face in sides[0] + sides[1]:
                    masks[row][face] = 2
                    sided += 1
        for (key, vertices, faces), mask in zip(rows, masks):
            if (mask == 0).any():
                result.append((section, key, vertices, faces[mask == 0]))
            if (mask == 2).any():
                result.append((section, ~key, vertices, faces[mask == 2]))
    return result, dict(duplicateFaces=removed, frontOnlyFaces=sided)


def tiles(batches, matrix, aliases, materials, source_sections=False, cell_size=192, owners_by_batch=None):
    pages = defaultdict(list)
    for batch, (section, key, v, faces) in enumerate(batches):
        owners = owners_by_batch.get(batch) if owners_by_batch else None
        positions = matrix(v[:, :3])
        triangles = positions[faces]
        normals = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
        vertex_normals = np.zeros_like(positions)
        for corner in faces.T:
            np.add.at(vertex_normals, corner, normals)
        length = np.linalg.norm(vertex_normals, axis=1)
        ok = length > 1e-7
        vertex_normals[ok] /= length[ok, None]
        vertex_normals[~ok, 2] = 1
        cells = np.floor(triangles[:, :, :2].mean(axis=1) / cell_size).astype(int)
        unique, inverse = np.unique(cells, axis=0, return_inverse=True)
        gpu = np.ones((len(v), 10), "<f4")
        gpu[:, :3], gpu[:, 3:6], gpu[:, 7:9] = positions, vertex_normals, v[:, 3:5]
        color = gpu.view("<u4")[:, 6]
        color[:] = 0xFFFFFFFF
        if v.shape[1] in (8,9):
            r, g, b = (v[:, 5:8].clip(0, 1)*255).round().astype("<u4").T
            alpha = (v[:,8].clip(0,1)*255).round().astype("<u4") if v.shape[1]==9 else np.uint32(255)
            color[:] = alpha << 24 | r << 16 | g << 8 | b
        for i, cell in enumerate(unique):
            select = inverse == i
            triangles_here = faces[select].ravel()
            keys, indices = np.unique(triangles_here, return_inverse=True)
            tex = aliases.get(key, aliases[0])
            usage, blend, _, _ = materials[tex][1]
            page=(*cell,section) if source_sections else tuple(cell)
            piece = (tex, gpu[keys], indices.astype("<u4"), usage, blend)
            pages[page].append(piece if owners is None else (*piece, owners[select]))
    return pages


def batch_opaque(pieces, render_order=None):
    # Keep alpha submission order and keep opaque groups local enough for
    # per-draw light selection and frustum culling.
    opaque=defaultdict(list)
    transparent=[]
    for piece in pieces:
        tex,vertices,indices,usage,blend=piece
        if blend:
            transparent.append(piece)
            continue
        mid=(vertices[:,:3].min(axis=0)+vertices[:,:3].max(axis=0))*.5
        opaque[(tex,usage,*np.floor(mid/32).astype(int))].append(piece)
    result=[]
    for group in opaque.values():
        if len(group)==1:
            result.extend(group)
            continue
        tex,_,_,usage,blend=group[0]
        offset=0
        rows=[]
        faces=[]
        for _,vertices,indices,_,_ in group:
            rows.append(vertices)
            faces.append(indices+offset)
            offset+=len(vertices)
        result.append((tex,np.concatenate(rows),np.concatenate(faces),usage,blend))
    render_order = render_order or {}
    return sorted(result, key=lambda p: render_order.get(p[0],0)) + sorted(transparent, key=lambda p: render_order.get(p[0],0))


def write_oracle(path, sid, pieces, fixture_ranges=None):
    vertices = np.concatenate([piece[1] for piece in pieces])
    bounds = np.r_[vertices[:, :3].min(axis=0), vertices[:, :3].max(axis=0)]
    head = bytearray(128)
    head[:8] = b"W2ORCL2\0"
    vcount = icount = 0
    draws, indices, shadows, order = [], [], [], [[], []]
    shadow_end = 0
    for ordinal, piece in enumerate(pieces):
        tex, v, ix, usage, blend = piece[:5]
        casts_shadow = usage != 1 and not blend
        if len(piece) == 6:
            labels = piece[5]
            require(len(labels)*3 == len(ix), "KANTO fixture labels diverged from draw indices")
            edges = np.r_[0, np.flatnonzero(labels[1:] != labels[:-1])+1, len(labels)]
            for first, end in zip(edges[:-1], edges[1:]):
                if labels[first]:
                    fixture_ranges.extend(struct.pack("<6I", labels[first]-1, sid, ordinal,
                                                     first*3, (end-first)*3,
                                                     shadow_end+first*3 if casts_shadow else 0xffffffff))
        extent = np.r_[v[:, :3].min(axis=0), v[:, :3].max(axis=0)]
        draws.append(struct.pack("<5I6f", tex, vcount, len(v), icount, len(ix), *extent))
        indices.append(ix)
        order[bool(blend)].append(len(draws) - 1)
        if casts_shadow:
            shadows.append(ix + vcount)
            shadow_end += len(ix)
        vcount += len(v)
        icount += len(ix)
    n = len(draws)
    shadow_count = sum(len(s) for s in shadows)
    struct.pack_into("<12I6f", head, 8, 1, 128, sid, vcount, icount, n, n, n, shadow_count, bool(shadow_count),
                     len(order[0]), len(order[1]), *bounds)
    with path.open("wb") as f:
        f.write(head)
        f.write(vertices.tobytes())
        f.write(np.concatenate(indices).tobytes())
        f.write(b"".join(draws))
        f.write(b"\xff" * 64 * n)
        f.write(bytes(4 * n))
        if shadows:
            f.write(np.concatenate(shadows).astype("<u4").tobytes())
            f.write(struct.pack("<3I", 0, 0, shadow_count))
        f.write(np.asarray(order[0] + order[1], "<u4").tobytes())
    return dict(sourceSection=sid, sourceMeshCount=n, sourceVertexCount=vcount, sourceIndexCount=icount,
                bounds=bounds.tolist(), containsPanorama=False)


UG2_FACE = np.dtype([("group", "u1"), ("corner", "u1"), ("surface", "u1"), ("flags", "u1"),
                    ("height", "<i2"), ("unused", "<u2"), ("p", "<i2", (3, 4))])


def collision(raw, transform):
    polygons = np.frombuffer(raw, UG2_FACE)
    polygons = polygons[polygons["group"] == 0]
    if not len(polygons):
        return None, {}
    values = polygons["p"].transpose(0, 2, 1).astype(float)
    values *= [.125, .125, 1 / 256]
    values[:, :, 2] += polygons["height"][:, None]
    values = values[:, :, [0, 2, 1]]
    values[:, :, 2] *= -1
    render = transform(values)
    # Rendering is Z-up in W2C; MW's physics positions are Y-up.
    p = render[:, :, [1, 2, 0]].copy()
    p[:, :, 0] *= -1
    quad = polygons["flags"] & 0x10 != 0
    triangles = np.concatenate([p[:, [0, 1, 2]], p[quad][:, [0, 2, 3]]])
    src = np.concatenate([polygons["surface"], polygons["surface"][quad]])
    vertical = polygons["flags"] & 2 != 0
    walls = np.concatenate([vertical, vertical[quad]])
    return triangles, walls, src


def previous_collision(preserved):
    """Parse the previous world's WMC1 collision into pack_collision parts."""
    for key, asset in preserved.assets.items():
        if asset["kind"] != 60:
            continue
        data = preserved.read_id(key) if hasattr(preserved, "read_id") else preserved.read(asset)
        if len(data) < 20 or data[:4] != b"WMC1":
            return None
        magic, version, count, nodes, surfaces = struct.unpack_from("<IIIII", data, 0)
        if version != 1 or count <= 0 or surfaces <= 0:
            return None
        offset = 20 + surfaces * 80 + nodes * 32
        triangles = np.frombuffer(data, "<f4", count * 9, offset).reshape(-1, 3, 3).astype("<f4")
        flags = np.frombuffer(data, "<u4", count * 2, offset + count * 36).reshape(-1, 2)
        walls = flags[:, 1] != 0
        src = flags[:, 0].astype(np.uint32)
        return (triangles, walls, src)
    return None

def pack_collision(parts, *, leaf_size=8):
    if not parts:
        return None, {}
    triangles, walls, src = (np.concatenate(items) for items in zip(*parts))
    cross = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
    swap = (~walls) & (cross[:, 1] < 0)
    triangles[swap] = triangles[swap][:, [0, 2, 1]]
    keep = np.linalg.norm(cross, axis=1) > .00001
    triangles, walls, src = triangles[keep], walls[keep], src[keep]
    surfaces = np.where(walls, 2, np.where(src == 1, 0, 1)).astype("<u4")
    names = ["asphalt", "concrete", "wall"]
    nodes, leaves = bytearray(), []
    used = 0
    centers = triangles.mean(axis=1)

    def build(ids):
        nonlocal used
        n = len(nodes) // 32
        nodes.extend(bytes(32))
        values = triangles[ids].reshape(-1, 3)
        bounds = np.r_[values.min(axis=0), values.max(axis=0)]
        if len(ids) <= leaf_size:
            left, right = used, 0x80000000 | len(ids)
            values = np.empty((len(ids), 11), "<u4")
            values[:, :9] = triangles[ids].reshape(-1, 9).view("<u4")
            values[:, 9], values[:, 10] = surfaces[ids], walls[ids]
            leaves.append(values.tobytes())
            used += len(ids)
        else:
            axis = np.argmax(bounds[3:] - bounds[:3])
            ids = ids[np.argsort(centers[ids, axis], kind="stable")]
            mid = len(ids) // 2
            left, right = build(ids[:mid]), build(ids[mid:])
        struct.pack_into("<6f2I", nodes, n * 32, *bounds, left, right)
        return n

    if not len(triangles):
        return None, {}
    require(len(triangles) <= 4_000_000, "WMC triangle limit")
    build(np.arange(len(triangles)))
    meta = dict(encoding="wmc1", triangleCount=used, nodeCount=len(nodes) // 32, surfaceCount=len(names))
    header = struct.pack("<4s4I", b"WMC1", 1, used, meta["nodeCount"], len(names))
    return header + b"".join(name.encode().ljust(80, b"\0") for name in names) + nodes + b"".join(leaves), meta


def bayview_collision(raw, transform, manifest):
    rows = np.frombuffer(raw, "<u4").reshape(-1, 11)
    points = rows[:, :9].view("<f4").reshape(-1, 3, 3)
    walls, surfaces = rows[:, 10] != 0, rows[:, 9]
    # CRIB_1 is inside the shutter. Probe the vehicle footprint on the nearby free-roam road.
    garage = np.asarray(manifest["garage"])
    nearby = ((points.min(axis=1) <= garage+[110,10,110]) & (points.max(axis=1) >= garage-[110,10,110])).all(axis=1)
    a, b, c = points[nearby & ~walls].transpose(1,0,2)
    local_surfaces = surfaces[nearby & ~walls]
    ab, ac = b-a, c-a
    determinant = ab[:,0]*ac[:,2]-ab[:,2]*ac[:,0]
    def road_height(p):
        d = p-a
        with np.errstate(divide="ignore",invalid="ignore"):
            u = (d[:,0]*ac[:,2]-d[:,2]*ac[:,0])/determinant
            v = (ab[:,0]*d[:,2]-ab[:,2]*d[:,0])/determinant
        hits = (abs(determinant)>1e-6) & (u>=0) & (v>=0) & (u+v<=1)
        heights = a[hits,1]+u[hits]*ab[hits,1]+v[hits]*ac[hits,1]
        pavement = heights[(local_surfaces[hits]==1) & (abs(heights-p[1])<2)]
        if len(pavement):
            h = pavement[np.argmin(abs(pavement-p[1]))]
            if not np.any((heights>h+.3) & (heights<h+5)):
                return h
        return None
    for x,y,z,dx,dz in manifest.pop("approaches"):
        spawn = np.array([x,y,z])
        direction = np.array([dx,0,dz])/math.hypot(dx,dz)
        right = np.array([direction[2],0,-direction[0]])
        heights = [road_height(spawn + forward*direction + across*right)
                   for forward,across in [(0,0),(-2.8,-1.2),(-2.8,1.2),(2.8,-1.2),(2.8,1.2)]]
        if all(h is not None for h in heights) and max(heights)-min(heights)<1:
            # Exclude walls intersecting the vehicle's oriented clearance box.
            wall_points = points[nearby & walls]-spawn
            local = np.stack((wall_points@direction,wall_points[:,:,1],wall_points@right),axis=2)
            if np.any(((local.min(axis=1)<[3.2,2.5,1.4]) & (local.max(axis=1)>[-3.2,-.3,-1.4])).all(axis=1)):
                continue
            spawn[1] = heights[0]
            break
    else:
        raise ValueError("No clear road outside the Bayview safehouse")
    def to_physics(vertices):
        return transform(vertices)[..., [1, 2, 0]] * np.array([-1, 1, 1], "<f4")
    position = to_physics(spawn)
    heading = to_physics(spawn+direction)-position
    heading /= np.linalg.norm(heading)
    manifest["safehouseForward"] = [float(heading[0]),float(heading[2])]
    position[1] += 1.2
    manifest["safehouse"] = position.tolist()
    return to_physics(points), walls, surfaces


def hpr_collision(raw, transform):
    """Contact triangles exported by the HPR converter ("ZLHP"): 9 floats and a
    wall flag per triangle, in assembly space."""
    if raw[:4] != b"ZLHP":
        return None
    version, count = struct.unpack_from("<II", raw, 4)
    require(version == 1 and count <= 2_000_000 and len(raw) == 12 + count * 40, "HPR collision format")
    if not count:
        return None
    rows = np.frombuffer(raw, "<f4", count * 9, 12).reshape(-1, 3, 3)
    flags = np.frombuffer(raw, "<u4", count, 12 + count * 36)
    points = transform(rows.reshape(-1, 3)).reshape(-1, 3, 3)
    return points, (flags & 1).astype(bool), np.zeros(count, dtype="u1")

def read_assembly(package):
    with zipfile.ZipFile(package) as archive:
        manifest = json.loads(archive.read("placement.json"))
        city = manifest["assembly"] == "ug2-bayview"
        require(len(archive.infolist()) <= 10000 and sum(e.file_size for e in archive.infolist()) <= (2048 if city else 256) << 20,
                "Assembly input size")
        hpr = manifest["assembly"].startswith("hpr-")
        require(manifest["assembly"].startswith(("ug2-", "hpr-")), "MW collision export currently supports Underground 2")
        meshes = sorted(n for n in archive.namelist() if re.fullmatch(r"sections/[0-9]+\.bin", n)) if city else ["mesh.bin"]
        require(meshes, "Empty world geometry")
        batches=[]
        for name in meshes:
            decoded=read_batches(archive.read(name),manifest.get("vertexColors",False))
            if city:
                section=int(Path(name).stem)
                decoded=[(section,key,v,f) for _,key,v,f in decoded]
            batches.extend(decoded)
        transform = placement(manifest, batches)
        source = {"assembly": manifest["assembly"], "packageSha256": hash_bytes(package.read_bytes())}
        textures = {}
        neutral = struct.pack("<5I4B", 1, 1, 0x41424752, 0, 1, 145, 147, 145, 255)
        names = set(archive.namelist())
        for key in sorted({0, *(int(n[9:17],16) for n in names if re.fullmatch(r"textures/[0-9a-f]{8}\.bin",n))}):
            name = f"textures/{key:08x}.bin"
            if key and name not in names:
                continue
            textures[key] = archive.read(name) if key else neutral
        # Hot Pursuit Remastered pages carry no UG2 collision stream yet; the native
        # contact bank is still reported as unconverted by the extractor.
        contacts = bayview_collision(archive.read("faces.bin"),transform,manifest) if city else (hpr_collision(archive.read("collision.bin"), transform) if hpr else collision(archive.read("collision.bin"), transform))
        if manifest.get("hprProjectPlacement"):
            # GPU pages and WMC use the same established axis mappings as editor_mesh.
            editor_transform = transform
            if contacts is not None:
                pts, walls, surfaces = contacts
                contacts = pts[:, :, [2, 1, 0]], walls, surfaces
            def transform(vertices):
                return np.asarray(editor_transform(vertices)[..., [0, 2, 1]] * [1, -1, 1], "<f4")
            # ZIP entry timestamps and compression are not part of a project's identity.
            payload = hashlib.sha256()
            for name in sorted(archive.namelist()):
                with archive.open(name) as entry:
                    payload.update(name.encode("utf-8") + b"\0" + hashlib.file_digest(entry, "sha256").digest())
            source["packageSha256"] = payload.hexdigest()
        # An edited placement supplies its visual mesh in the editor scene.
        # Its original extents still determine the native collision pivot.
        return ([] if manifest.get("separateVisual") else batches), transform, textures, contacts, source, manifest


def saved_collision(raw):
    magic, version, count, nodes, names = struct.unpack_from("<4s4I", raw)
    at = 20+names*80+nodes*32
    require(magic == b"WMC1" and version == 1 and names == 3 and at+count*44 == len(raw),
            "ZL 衝突データの形式が一致しません")
    surfaces = [raw[20+i*80:20+(i+1)*80].split(b"\0", 1)[0] for i in range(names)]
    require(surfaces == [b"asphalt", b"concrete", b"wall"], "ZL 衝突マテリアル")
    rows = np.frombuffer(raw, "<u4", count*11, at).reshape(-1, 11)
    return rows[:, :9].copy().view("<f4").reshape(-1, 3, 3), rows[:, 10] != 0, (rows[:, 9] == 0).astype("u1")


def installed_texture_keys(base, generation):
    folder = base.parent/"generations"/generation
    roots = [folder/"World"]
    roots.extend(parent/name/"World" for parent in (folder/"Components",base.parent/"AddOns") for name in ("TriCityBay","WorldUnited"))
    keys = set()
    for root in roots:
        path = root/"L5RA.w2i"
        if not path.is_file():
            continue
        require(path.stat().st_size <= 64 << 20, "W2C 区画索引が大きすぎます")
        data = path.read_bytes()
        require(data[:8] == b"W2SRCI1\0", "未対応の W2C 区画索引")
        count, = struct.unpack_from("<I",data,48)
        require(count <= 131072 and 256+count*128 <= len(data),"W2C アセット索引")
        for i in range(count):
            at = 256+i*128
            kind, = struct.unpack_from("<I",data,at+32)
            if kind != 32:
                continue
            offset, size = struct.unpack_from("<QI",data,at+64)
            meta = json.loads(data[offset:offset+size])
            if not meta["variant"]:
                keys.add(int(meta["sourceTextureHash"],16))
    return keys


def preserved_overlay(reader, path, base_id):
    mount = json.loads((path/"mount.json").read_bytes())
    require(mount["schema"] == 1 and mount["baseBuildId"] == base_id and reader.build.hex() == mount["buildId"] and
            hash_bytes(reader.index) == mount["indexSha256"], "既設 ZL パッケージの世代が一致しません")
    definition = json.loads(reader.read(1,"world-definition"))
    require(definition["runtime"] in ("ZL.World.Loader", "ZL.WorldPort") and definition["baseBuildId"] == base_id,
            "既設 ZL パッケージの種類が異なります")
    raw = reader.read(11,"effective-materials")
    count, = struct.unpack_from("<I",raw,12)
    require(raw[:8] == b"W2MATB1\0" and len(raw) == 128+count*88, "既設 ZL マテリアルの形式が異なります")
    rows = {struct.unpack_from("<I",raw,pos)[0]:raw[pos:pos+88] for pos in range(128,len(raw),88)}
    assets = list(reader.assets.values())
    pages = {a["metadata"]["sourceSection"]:a for a in assets if a["kind"] == 21}
    contacts = saved_collision(reader.read(60,"collision")) if reader.contains(60,"collision") else None
    return rows, pages, contacts, definition.get("placements", [definition["placement"]] if "placement" in definition else [])


def compile_assembly(package, base, output, repacker, w2c_compiler, additional=(), previous=None,
                     seacrest_project=None, cell_size=None, mapng_materials=None):
    # The embedded Windows Python uses a ._pth and omits the entry script directory.
    sys.path.insert(0, str(w2c_compiler))
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from bundle import Reader, Writer, canonical
    from contextlib import ExitStack

    stock = base.name.lower() == "l2ra.bun"
    build_id = hash_bytes(base.read_bytes()) if stock else json.loads(base.read_bytes())["generation"]
    require(re.fullmatch(r"[0-9a-f]{64}", build_id) and not output.exists(), "Use a W2C installation and new assembly folder")
    with ExitStack() as stack:
        preserved = Reader(previous/"World") if previous else None
        if preserved:
            stack.callback(preserved.close)
        context = json.loads(seacrest_project.read_bytes()) if seacrest_project else None
        require(not context or (not stock and previous is None), "Seacrest requires an independent W2C addon")
        packages = (package, *additional)
        mapng = any(item.suffix.lower() == ".zlworld" for item in packages)
        require(not mapng or (stock and not previous and all(item.suffix.lower() == ".zlworld" for item in packages)),
                "MapNG batch requires a stock MW base and only standalone projects")
        require(not mapng_materials or mapng, "MapNG material overrides require MapNG projects")
        materials = None
        if mapng_materials:
            from kanto_materials import KantoMaterials
            materials = KantoMaterials(mapng_materials)
        return compile_world(packages,base,build_id,output,repacker,previous,preserved,Writer,canonical,context,
                             requested_cell_size=cell_size or (250 if mapng else None), materials=materials)


def page_vertices(pieces):
    return sum(len(piece[1]) for piece in pieces)


def split_cell(pieces, key, x0, z0, size, limit, depth):
    """Split one cell into 2x2 sub-cells while it exceeds the page vertex budget.

    The offline compiler input is capped at 64 MiB and dense districts can exceed it
    in a single cell. Bounds are carried explicitly so a sub-cell can split again.
    Piece indices stay flat 1-D like the ones produced by tiles().
    """
    if page_vertices(pieces) <= limit or depth == 0:
        return {key: pieces}
    mx, mz = x0 + size / 2, z0 + size / 2
    buckets = defaultdict(lambda: defaultdict(list))
    for piece in pieces:
        tex, v, ix, usage, blend = piece[:5]
        tri = np.asarray(ix).reshape(-1, 3)
        centroid = np.asarray(v)[tri][:, :, :3].mean(axis=1)
        sx = centroid[:, 0] >= mx
        sz = centroid[:, 1] >= mz
        for sub in range(4):
            mask = (sx == bool(sub & 1)) & (sz == bool(sub >> 1))
            if not mask.any():
                continue
            faces = tri[mask]
            keys, inverse = np.unique(faces.ravel(), return_inverse=True)
            labels = piece[5][mask] if len(piece) == 6 else None
            buckets[sub][tex].append((v[keys], inverse.reshape(-1, 3), usage, blend, labels))
    result = {}
    for sub, rows in buckets.items():
        merged = []
        for tex, parts in rows.items():
            vertices = np.concatenate([part[0] for part in parts])
            offset = 0
            faces = []
            for part in parts:
                faces.append((part[1] + offset).astype("<u4"))
                offset += len(part[0])
            piece = (tex, vertices, np.concatenate(faces).reshape(-1), parts[0][2], parts[0][3])
            if any(part[4] is not None for part in parts):
                piece += (np.concatenate([part[4] if part[4] is not None else
                                           np.zeros(len(part[1]), "<u4") for part in parts]),)
            merged.append(piece)
        result.update(split_cell(merged, key + (sub,), x0 + (sub & 1) * size / 2,
                                 z0 + (sub >> 1) * size / 2, size / 2, limit, depth - 1))
    return result
def compile_world(packages,base,build_id,output,repacker,previous,preserved,Writer,canonical,seacrest=None,
                  requested_cell_size=None, materials=None):
    geometry = defaultdict(list)
    cell_size = 192
    all_textures, texture_hashes, parts, sources, manifests = {}, {}, [], [], []
    stock = base.name.lower() == "l2ra.bun"
    reserved = set() if stock else installed_texture_keys(base,build_id)
    old_rows, old_pages = {}, {}
    if preserved:
        old_rows, old_pages, contacts, manifests = preserved_overlay(preserved,previous,build_id)
        reserved.update(old_rows)
        sources.append({"previous":preserved.build.hex()})
        if contacts is not None:
            parts.append(contacts)
    previous_runtime = json.loads(preserved.read(1, "world-definition")).get("runtime") if preserved else None
    source_definition = json.loads(preserved.read(1, "world-definition")) if preserved else {}
    world_authoring = previous_runtime == "ZL.WorldPort"
    if world_authoring:
        require(all(item.suffix == ".glb" for item in packages), "WorldPort staged roads must be GLB")
        offset = np.asarray(source_definition["worldToRockport"], dtype="<f4")
        require(offset.shape == (3,) and np.isfinite(offset).all(), "Invalid WorldPort registration")
        visual_offset = offset[[0, 2, 1]] * np.array([1, 1, -1], dtype="<f4")
    triangle_count = 0
    environment_assets, scrolls, animations, emitters = {}, {}, [], set()
    visibility_zones=[]
    night_emissions={}
    fixtures = None
    if materials:
        from kanto_props import fixture_config
        fixtures = fixture_config(materials)
    fixture_summary = None
    fixture_ranges = bytearray()
    matched_fixture_tiles = set()
    world_fixtures = isinstance(fixtures, dict)
    def inputs():
        from editor_mesh import read_editor_mesh, mapng_meshes
        for item in packages:
            if item.suffix.lower() == ".zlworld":
                for raw, instance in mapng_meshes(item):
                    labels = None
                    entry = fixtures["tiles"].get(item.name) if world_fixtures else None
                    if entry and entry["instance"] == instance["id"]:
                        from kanto_props import fixture_owners
                        require(item.name not in matched_fixture_tiles and entry["sha256"] == hash_bytes(raw),
                                "KANTO fixture catalogue does not match the baked mesh")
                        require(all(instance.get(key, 0) == value for key, value in entry.get("placement", {}).items()),
                                "KANTO fixture catalogue does not match the baked mesh placement")
                        labels = fixture_owners(materials, entry, len(fixtures["props"])), {}
                        matched_fixture_tiles.add(item.name)
                    record = read_editor_mesh(item, raw=raw, mapng=instance, materials=materials, fixture_labels=labels)
                    record[4]["project"] = item.name
                    record[4]["placement"] = instance["id"]
                    yield item, record, labels[1] if labels else None
            elif item.suffix.lower() == ".glb":
                yield item, read_editor_mesh(item), None
            else:
                yield item, read_assembly(item), None
    for item, (batches, transform, textures, contacts, source, manifest), owners_by_batch in inputs():
        material_names = manifest.pop("materialNames", {})
        if seacrest:
            require(manifest.get("hprProjectPlacement") == seacrest["id"], "Seacrest placement ID")
        triangle_count += sum(len(faces) for _, _, _, faces in batches)
        sources.append(source)
        manifests.append(manifest)
        if world_authoring:
            for _, _, vertices, _, *_ in batches:
                vertices[:, :3] += visual_offset
            if contacts is not None:
                pts, walls, surfaces = contacts
                contacts = pts + visual_offset[[2, 1, 0]], walls, surfaces
        if contacts is not None:
            parts.append(contacts)
        ids = {}
        city = manifest["assembly"]=="ug2-bayview" and manifest.get("vertexColors",False)
        if city:
            with zipfile.ZipFile(item) as archive:
                environment=json.loads(archive.read("environment.json"))
        render_order = {}
        def register_texture(identity, raw, additive=False, tile=None, flags=None):
            digest = hashlib.sha256(b"zl.world/" + identity + raw).digest()
            alias, = struct.unpack("<I", digest[:4])
            nonce = 0
            while alias == 0 or alias in reserved or alias in texture_hashes and texture_hashes[alias] != digest:
                nonce += 1
                alias, = struct.unpack("<I",hashlib.sha256(digest+struct.pack("<I",nonce)).digest()[:4])
            if alias not in all_textures:
                dds, state = to_dds(raw)
                if tile is not None:
                    state=(*state[:3],tile)
                if flags is not None:
                    state=(*state[:2],flags,state[3])
                if additive:
                    state=(0,2,*state[2:])
                    emitters.add(alias)
                all_textures[alias] = dds,state
                texture_hashes[alias] = digest
            require(texture_hashes[alias] == digest, "Duplicate ZL texture alias")
            return alias

        if fixtures and fixture_summary is None:
            from kanto_props import fixture_assets
            environment_assets.update(fixture_assets(materials, fixtures, base, register_texture))
            if world_fixtures:
                fixture_summary = dict(movableProps=len(fixtures["props"]), types=sorted(fixtures["models"]))
            else:
                fixture_summary = dict(movableProps=len(fixtures), names=[row["name"] for row in fixtures])

        for key, raw in textures.items():
            if key in material_names:
                ids[key] = materials.register(material_names[key], register_texture)
                continue
            identity = b"bayview/"+struct.pack("<I",key) if city else b""
            additive = city and environment["names"].get(str(key)) in {"HEADLIGHTGLOW","SFX_FLARE_GLOWA","SFX_LIGHT_BEAMA"}
            tile=environment.get("tiling",{}).get(str(key)) if city else None
            draw_state=environment.get("textureStates",{}).get(str(key)) if city else None
            flags = draw_state["flags"] if draw_state else None
            name = (environment["names"].get(str(key)) or "") if city else ""
            # The Mylar, window lights and neon trim are separate skins around the
            # office tower. Older assemblies have no source sidedness to restore.
            if stock and flags is not None and name in (
                "ARC_OFFICEMYLARPANEL", "ARC_OFFICEWINDOW_C_B", "SGN_NEON_OUTLINE",
            ):
                flags |= BAYVIEW_FACADE_LAYER
            ids[key] = register_texture(identity,raw,additive,tile,flags)
            if draw_state:
                render_order[ids[key]]=draw_state["order"]
            if city:
                # These UG2 surfaces have lit pixels and dark backing. The
                # base texture doubles as a per-pixel emissive mask at night.
                if "NEON" in name and "NEONBASE" not in name:
                    night_emissions[ids[key]]=.56
                elif name.startswith(("ARC_OFFICEWIN","ARC_IP_LIT_WINDOW","ARC_WINDOWCOLORHOTEL",
                                      "ARC_PANLANDMARK","ARC_PANARAMABUILDING","ARC_SKYLINE",
                                      "ARC_CTOFFICE","ARC_TRUMPTOWER","ARC_OFFICEFANCYWINDO")):
                    night_emissions[ids[key]]=.36
        if city:
            for zone in environment["zones"]:
                ring=transform(np.array([[x,0,z] for x,z in zone["outline"]]))[:,:2]
                visibility_zones.append((ring,zone["sections"]))
            from bayview_environment import compile_environment, unlit_warning_lens
            scrolls.update({ids[int(k)]:v for k,v in environment["scrolls"].items() if int(k) in ids})
            for k,seq in environment["sequences"].items():
                frames=seq["frames"]
                if 1<len(frames)<=255 and all(f in ids for f in frames):
                    animations.append((seq["fps"],[ids[f] for f in frames]))
                    if int(k) not in frames:
                        ids[int(k)]=ids[frames[0]]
            lens = 0x9ed8f353  # SFX_BLINKORANGELIGHT on UG2 median signs and the marked signal lens
            if lens in textures and not any(ids[lens] in frames for _,frames in animations):
                off = register_texture(b"bayview/unlit-warning-lens",unlit_warning_lens(textures[lens]))
                emitters.add(ids[lens])
                animations.append((2,[ids[lens],off]))
            with zipfile.ZipFile(item) as archive:
                environment_assets,manifest["environment"]=compile_environment(archive,environment,transform,ids,base,build_id)
            animated = {frame for _, frames in animations for frame in frames}
            batches, face_stats = bayview_render_faces(batches, ids, all_textures, animated)
            manifest["environment"].update(face_stats)
            triangle_count -= face_stats["duplicateFaces"]
            for key in {key for _,key,_,_ in batches if key < 0}:
                original = ~key
                original_alias = ids[original]
                original_state = all_textures[original_alias][1]
                if not original_state[2]&2:
                    ids[key] = original_alias
                    continue
                alias = register_texture(b"bayview/front/"+struct.pack("<I",original), textures[original],
                                         tile=original_state[3], flags=original_state[2]&~2)
                ids[key] = alias
                render_order[alias] = render_order.get(original_alias,0)
                if ids[original] in night_emissions:
                    night_emissions[alias] = night_emissions[ids[original]]
                if ids[original] in scrolls:
                    scrolls[alias] = scrolls[ids[original]]
        if seacrest:
            # Same texture pixels and mip chain, independent sidedness for road
            # and terrain draws sharing the image with buildings or vegetation.
            front_layers = {0, 1, 7, 10, 14, 15}
            for key in sorted({key for layer, key, _, _ in batches if layer in front_layers}):
                state = all_textures[ids[key]][1]
                ids[~key] = register_texture(b"hpr/front/" + struct.pack("<I", key), textures[key],
                                             tile=state[3], flags=(state[2] & ~2) | 0x20000000)
            batches = [(layer, ~key if layer in front_layers else key, vertices, faces)
                       for layer, key, vertices, faces in batches]
        cell_size = requested_cell_size if requested_cell_size is not None else manifest.get("cellSize", 192)
        require(isinstance(cell_size, int) and 64 <= cell_size <= 8192, "Assembly cell size")
        require(not (owners_by_batch and city), "KANTO fixtures require the editor page route")
        for tile, pieces in tiles(batches, transform, ids, all_textures, city,cell_size=cell_size,
                                  owners_by_batch=owners_by_batch).items():
            geometry[tile].extend(batch_opaque(pieces,render_order) if city else pieces)
    bayview_flag = any(m["assembly"] == "ug2-bayview" for m in manifests)
    if bayview_flag:
        faces, face_meta = pack_collision(parts)
    else:
        page_budget = 400000
        split_geometry = {}
        for tile, pieces in geometry.items():
            split_geometry.update(split_cell(pieces, tile, tile[0] * cell_size, tile[1] * cell_size, cell_size, page_budget, 3))
        geometry = defaultdict(list, split_geometry)
        if seacrest or (parts and packages[0].suffix.lower() == ".zlworld"):
            from hpr_project import contact_banks
            # Stock replacement joins its banks into one BVH at load time.
            # Wider leaves keep the combined tree within the runtime node cap
            # while preserving every triangle and surface.
            pack_bank = pack_collision if seacrest else lambda group: pack_collision(group, leaf_size=16)
            banks = contact_banks(parts, pack_bank)
            face_meta = dict(encoding="wmc1", triangleCount=sum(meta["triangleCount"] for _, meta in banks),
                             nodeCount=sum(meta["nodeCount"] for _, meta in banks), banks=len(banks))
            if seacrest:
                from hpr_project import road_destination
                destination = road_destination(seacrest, placement(manifests[0], []), banks)
            else:
                require(face_meta["nodeCount"] + len(banks) - 1 < 1_000_000, "Stock collision BVH node limit")
        else:
            faces, face_meta = pack_collision(parts)
    bayview = any(m["assembly"] == "ug2-bayview" for m in manifests)
    # A WorldPort world already carries thousands of pages; keep its capacity.
    limit = 5535 if (seacrest or bayview or previous_runtime == "ZL.WorldPort") else 1023
    pages = len(geometry) + len(old_pages)
    if not 0 < pages <= limit:
        # Report the cell size that would fit the area instead of only failing.
        suggest = 0
        if geometry:
            xs = [tile[0] for tile in geometry]
            zs = [tile[1] for tile in geometry]
            span = (max(xs)-min(xs)+1) * (max(zs)-min(zs)+1)
            suggest = int((span/limit) ** .5 * cell_size) + 1
        require(False, f"Assembly page count {pages} exceeds {limit}; use cellSize >= {suggest}")
    # When appending to an existing world, keep its runtime flavour and its
    # Rockport-relative offset so the same loader can still render both worlds.
    # previous_runtime is resolved right after the overlay is read.
    previous_definition = json.loads(preserved.read(1, "world-definition")) if preserved else {}
    previous_offset = previous_definition.get("worldToRockport")
    runtime_name = previous_runtime if world_authoring else "ZL.StockRockport" if stock else "W2CMWPublic/Bayview" if bayview else (previous_runtime or "ZL.World.Loader")
    world = dict(runtime="W2CMWPublic/Seacrest" if seacrest else runtime_name, gameNativeClosureComplete=False, runtimeTrialReady=True,
                 baseBuildId=build_id, placements=manifests)
    if face_meta.get("banks") and not seacrest:
        world["contactBanks"] = face_meta["banks"]
    for carried in ("coordinateRevision", "source", "worldToRockport", "runtimeTrialReady", "gameNativeClosureComplete"):
        if carried in previous_definition:
            world[carried] = previous_definition[carried]
    source = dict(assemblies=sources)
    if seacrest:
        source.update(projectSha256=seacrest["projectSha256"], sourcePvsSha256=seacrest["sourceSha256"])
    bank = material_bank(all_textures,scrolls,animations,emitters,night_emissions)
    if materials:
        bank = materials.apply(bank)
    page_ids=list(zip((i for i in range(60000,65535) if i not in old_pages),sorted(geometry)))
    if visibility_zones:
        owners=[(page,cell[2]) for page,cell in page_ids if len(cell)==3]
        regions=bytearray(struct.pack("<3I",1,len(owners),len(visibility_zones)))
        for row in owners:
            regions.extend(struct.pack("<2H",*row))
        for ring,visible in visibility_zones:
            regions.extend(struct.pack("<2I",len(ring),len(visible)))
            regions.extend(ring.astype("<f4").tobytes())
            regions.extend(np.array(visible,dtype="<u2").tobytes())
        environment_assets[51,"environment/bayview-visibility"]=bytes(regions)
    if old_rows:
        rows = {**old_rows,**{struct.unpack_from("<I",bank,at)[0]:bank[at:at+88] for at in range(128,len(bank),88)}}
        header = bytearray(bank[:128])
        struct.pack_into("<I",header,12,len(rows))
        bank = bytes(header)+b"".join(rows[key] for key in sorted(rows))
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="zl-assembly-", dir=output.parent) as temp:
        temp = Path(temp)
        bank_path, oracle, packed = (temp / name for name in ("bank.bin", "cpu.bin", "gpu.bin"))
        bank_path.write_bytes(bank)
        staging = temp / "Assembly"
        compiler = Path(__file__)
        dependencies = ["editor_mesh.py"]
        if bayview:
            dependencies += ["bayview_environment.py","prop_attributes.py","mw_attribute_hash.py"]
        if face_meta.get("banks"):
            dependencies.append("hpr_project.py")
        if stock:
            dependencies.append("stock_rockport.py")
        if materials:
            dependencies.append("kanto_materials.py")
            if fixtures:
                dependencies += ["kanto_props.py", "bayview_environment.py", "prop_attributes.py", "mw_attribute_hash.py"]
        compiler_id = hash_bytes(compiler.read_bytes()+b"".join(compiler.with_name(name).read_bytes() for name in dependencies))
        writer = Writer(staging / "World", source, compiler_id, world)
        try:
            writer.add(1, "world-definition", canonical(world), role=3)
            writer.add(11, "effective-materials", bank, role=3)
            for (kind,name),data in environment_assets.items():
                writer.add(kind,name,data,role=3)
            if face_meta.get("banks"):
                for i, (data, meta) in enumerate(banks):
                    writer.add(60, "collision" if i == 0 else f"collision/{i}", data, meta,
                               count=meta["triangleCount"], stride=44)
            elif faces is not None:
                writer.add(60, "collision", faces, face_meta, count=face_meta["triangleCount"], stride=44)
            for alias, (dds, _) in sorted(all_textures.items()):
                writer.add(32, f"texture/{alias:08x}", dds, dict(sourceTextureHash=f"{alias:08x}", variant=False))
            if preserved:
                for a in preserved.assets.values():
                    kind = a["kind"]
                    if kind != 32 and (not world_authoring or kind in (1, 11, 21, 60)):
                        continue
                    meta = dict(a["metadata"])
                    name = meta.pop("sourceKey")
                    refs = [(role, target_kind, preserved.assets[target]["metadata"]["sourceKey"])
                            for role, target_kind, target in a["deps"]]
                    writer.add(kind, name, preserved.read(kind, name), meta,
                               count=a["count"], stride=a["stride"], dependencies=refs,
                               role=preserved.blocks[a["first"]][4] if a["blocks"] else 2)
                bank_hash = hashlib.sha256(bank).digest()
                for sid,a in sorted(old_pages.items()):
                    meta = dict(a["metadata"])
                    name = meta.pop("sourceKey")
                    page = bytearray(preserved.read(21,name))
                    page[168:200] = bank_hash
                    page[200:204] = bytes(4)
                    struct.pack_into("<I",page,200,zlib.crc32(page[:256]))
                    if "sha256" in meta:
                        meta["sha256"] = hash_bytes(page)
                    refs = [(role, kind, preserved.assets[target]["metadata"]["sourceKey"])
                            for role, kind, target in a["deps"]]
                    writer.add(21,name,bytes(page),meta,count=a["count"],stride=a["stride"],
                               dependencies=refs)
            for sid, cell in page_ids:
                pieces=geometry[cell]
                meta = write_oracle(oracle, sid, pieces, fixture_ranges)
                run = subprocess.run([str(repacker), str(oracle), str(bank_path), str(packed), "--lz4"],
                                     capture_output=True, check=False, timeout=60)
                require(run.returncode == 0, f"W2C page compilation (section {sid}): " + run.stderr.decode(errors="replace"))
                meta.update(json.loads(run.stdout))
                writer.add(21, f"section/{sid}", packed.read_bytes(), meta,
                           count=meta["clusters"], stride=40, dependencies=[(3, 11, "effective-materials")])
                packed.unlink()
            if world_fixtures:
                require(matched_fixture_tiles == set(fixtures["tiles"]) and fixture_ranges,
                        "KANTO fixture export requires all catalogue tiles")
                from kanto_props import pack_fixture_ranges
                writer.add(61, "native/kanto-fixture-ranges",
                           pack_fixture_ranges(fixture_ranges, len(fixtures["props"])), {})
            result = writer.finish()
        finally:
            writer.close()
        index = staging / "World/L5RA.w2i"
        mount = dict(schema=1, baseBuildId=build_id, buildId=result["buildId"], indexSha256=hash_bytes(index.read_bytes()))
        if seacrest:
            mount["destination"] = {"position": destination["position"], "forward": destination["forward"]}
        (staging / "mount.json").write_bytes(canonical(mount))
        staging.rename(output)
    return dict(pages=len(geometry)+len(old_pages), preservedPages=len(old_pages),
                textures=len(all_textures)+len(old_rows),triangles=triangle_count,
                collision=face_meta,buildId=result["buildId"],placements=manifests,
                **({"cellSize": requested_cell_size} if requested_cell_size is not None else {}),
                **({"materials": materials.report()} if materials else {}),
                **({"fixtures": fixture_summary} if fixture_summary else {}),
                **({"destination": destination} if seacrest else {}))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("package", "base", "output", "repacker", "w2c_compiler"):
        parser.add_argument(name, type=Path)
    parser.add_argument("additional", type=Path, nargs="*")
    # Large districts hold hundreds of cell packages, which overflows the Windows
    # command line; the caller can hand over a list file instead.
    parser.add_argument("--packages-file", type=Path)
    parser.add_argument("--previous", type=Path)
    parser.add_argument("--seacrest-project", type=Path)
    parser.add_argument("--cell-size", type=int)
    parser.add_argument("--mapng-materials", type=Path)
    options = parser.parse_args()
    listed = []
    if options.packages_file:
        listed = [Path(line.strip()) for line in options.packages_file.read_text(encoding="utf-8").splitlines() if line.strip()]
    del options.packages_file
    options.package = listed[0] if listed else options.package
    options.additional = listed[1:] if listed else options.additional
    print(json.dumps(compile_assembly(**vars(options))))
