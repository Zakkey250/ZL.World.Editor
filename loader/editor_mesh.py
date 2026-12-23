"""Read geometry and materials baked by ZL's scene exporter."""
import io
import base64
import json
import math
import struct
import zipfile

import numpy as np
from PIL import Image

from compile_assembly import hash_bytes, require


def matrix(node):
    if "matrix" in node:
        return np.array(node["matrix"]).reshape(4, 4).T
    x, y, z, w = node.get("rotation", [0, 0, 0, 1])
    rotation = np.array([
        [1 - 2*(y*y + z*z), 2*(x*y - z*w), 2*(x*z + y*w)],
        [2*(x*y + z*w), 1 - 2*(x*x + z*z), 2*(y*z - x*w)],
        [2*(x*z - y*w), 2*(y*z + x*w), 1 - 2*(x*x + y*y)],
    ])
    result = np.eye(4)
    result[:3, :3] = rotation * node.get("scale", [1, 1, 1])
    result[:3, 3] = node.get("translation", [0, 0, 0])
    return result


def mapng_meshes(path):
    """Yield the placed models from one self-contained MapNG project."""
    with zipfile.ZipFile(path) as archive:
        entry = archive.getinfo("scene.json")
        require(entry.file_size <= 128 << 20, "MapNG project scene exceeds 128 MiB")
        project = json.loads(archive.read(entry))
    require(project.get("format") == "zl-world" and project.get("version") == 1 and
            project.get("landscape") == "source", "Expected a MapNG source project")
    supported = {"format", "version", "name", "landscape", "objects", "models", "carpDrafts", "grid", "floor"}
    require(not any(value for key, value in project.items() if key not in supported),
            "MapNG batch cannot bake additional editor layers or edits")
    for model in project["objects"]:
        if model.get("hidden"):
            continue
        mesh = project["models"][model["type"]]
        require(mesh["format"] == "mapng", "MapNG batch requires embedded MapNG models")
        yield base64.b64decode(mesh["data"], validate=True), model


def read_editor_mesh(path, *, raw=None, mapng=None, materials=None, fixture_labels=None):
    if raw is None:
        require(path.stat().st_size <= 128 << 20, "シーンのメッシュが 128 MB を超えています")
        raw = path.read_bytes()
    require(28 <= len(raw) <= 128 << 20, "GLB size")
    magic, version, length, json_len, json_tag = struct.unpack_from("<4sIII4s", raw)
    require(magic == b"glTF" and version == 2 and length == len(raw) and json_tag == b"JSON", "無効な GLB")
    frame = json.loads(raw[20:20 + json_len])
    data_len, data_tag = struct.unpack_from("<I4s", raw, 20 + json_len)
    data = memoryview(raw)[28 + json_len:]
    require(data_tag == b"BIN\0" and data_len == len(data), "GLB のバイナリが破損しています")
    require(not frame.get("extensionsRequired"), "必須 glTF 拡張が使われています")

    def view(index):
        entry = frame["bufferViews"][index]
        start, count = entry.get("byteOffset", 0), entry["byteLength"]
        require(entry["buffer"] == 0 and 0 <= start <= start + count <= len(data), "無効な GLB バッファ")
        return entry, data[start:start + count]

    def accessor(index):
        entry = frame["accessors"][index]
        require("sparse" not in entry, "Sparse GLB accessor is unsupported")
        dtype = np.dtype({5121: "u1", 5123: "<u2", 5125: "<u4", 5126: "<f4"}[entry["componentType"]])
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[entry["type"]]
        group, blob = view(entry["bufferView"])
        stride = group.get("byteStride", width*dtype.itemsize)
        offset, count = entry.get("byteOffset", 0), entry["count"]
        require(0 < count <= 12_000_000 and stride >= width*dtype.itemsize, "無効な GLB アクセサ")
        values = np.ndarray((count, width), dtype, blob, offset, (stride, dtype.itemsize))
        if entry.get("normalized") and dtype.kind == "u":
            return values.astype(np.float32) / np.iinfo(dtype).max
        return values

    textures, material_names = {}, {}

    def material_texture(material_id):
        key = material_id + 1
        mat = frame["materials"][material_id] if material_id >= 0 else {}
        pbr = mat.get("pbrMetallicRoughness", {})
        sample = pbr.get("baseColorTexture")
        if mapng is not None and sample and (name := mat.get("name")) and materials and materials.has(name):
            material_names[key] = name
            textures[key] = b""
            return key, sample
        if key not in textures:
            if sample:
                image = frame["images"][frame["textures"][sample["index"]]["source"]]
                with Image.open(io.BytesIO(view(image["bufferView"])[1])) as decoded:
                    decoded.thumbnail((4096, 4096))
                    # The MW page loader admits at most 16 MiB including the
                    # 128-byte DDS header. Oversize dependencies block the page.
                    while decoded.width * decoded.height * 4 + 128 > 16 << 20:
                        decoded.thumbnail((max(1, decoded.width // 2), max(1, decoded.height // 2)))
                    rgba = np.asarray(decoded.convert("RGBA")).astype(np.float32) / 255
            else:
                rgba = np.ones((1, 1, 4), np.float32)
            factor = np.array(pbr.get("baseColorFactor", [1, 1, 1, 1]))
            rgba[:, :, :3] *= np.where(factor[:3] <= .0031308, 12.92*factor[:3], 1.055*factor[:3]**(1/2.4)-.055)
            rgba[:, :, 3] *= factor[3]
            alpha = {"OPAQUE": 0, "MASK": 1, "BLEND": 2}[mat.get("alphaMode", "OPAQUE")]
            if alpha == 1:
                rgba[:, :, 3] = rgba[:, :, 3] >= mat.get("alphaCutoff", .5)
            h, w = rgba.shape[:2]
            textures[key] = struct.pack("<5I", w, h, 0x41424752, alpha, 1) + (rgba.clip(0, 1)*255).round().astype("u1").tobytes()
        return key, sample

    batches, physics = [], []
    visited = set()

    roots = frame["scenes"][frame.get("scene", 0)]["nodes"]
    placement = np.eye(4)
    if mapng is not None:
        low, high = np.full(3, np.inf), np.full(3, -np.inf)
        def bounds(index, parent):
            node = frame["nodes"][index]
            transform = parent @ matrix(node)
            if "mesh" in node:
                for primitive in frame["meshes"][node["mesh"]]["primitives"]:
                    attrib = frame["accessors"][primitive["attributes"]["POSITION"]]
                    a, b = np.asarray(attrib["min"]), np.asarray(attrib["max"])
                    center = transform[:3, :3] @ ((a + b) / 2) + transform[:3, 3]
                    extent = np.abs(transform[:3, :3]) @ ((b - a) / 2)
                    np.minimum(low, center - extent, out=low)
                    np.maximum(high, center + extent, out=high)
            for child in node.get("children", []):
                bounds(child, transform)
        for index in roots:
            bounds(index, np.eye(4))
        x, y, z = (mapng.get(key, 0) for key in ("pitch", "rotation", "roll"))
        cx, cy, cz = map(math.cos, (x, y, z))
        sx, sy, sz = map(math.sin, (x, y, z))
        rotation_x = np.array([[1,0,0],[0,cx,-sx],[0,sx,cx]])
        rotation_y = np.array([[cy,0,sy],[0,1,0],[-sy,0,cy]])
        rotation_z = np.array([[cz,-sz,0],[sz,cz,0],[0,0,1]])
        pivot = (low + high) / 2
        pivot[1] = low[1]
        placement[:3, :3] = mapng["scale"] * (rotation_y @ rotation_x @ rotation_z)
        placement[:3, 3] = np.asarray(mapng["p"]) - placement[:3, :3] @ pivot
        require(np.isfinite(placement).all() and mapng["scale"] > 0, "MapNG model placement")

    def visit(index, parent):
        require(index not in visited, "GLB ノードの循環または重複")
        visited.add(index)
        node = frame["nodes"][index]
        transform = parent @ matrix(node)
        if "mesh" in node:
            contact = node.get("extras", {}).get("zlCollision")
            if mapng is not None:
                name = node.get("name", "")
                if name.startswith(("terrain_", "center_terrain")):
                    contact = "ground"
                elif name.startswith(("building_", "barrier_", "fence_")):
                    contact = "wall"
            collision_only = node.get("extras", {}).get("zlCollisionOnly", False)
            frs_contact = node.get("extras", {}).get("zlFrsContact")
            for primitive_index, primitive in enumerate(frame["meshes"][node["mesh"]]["primitives"]):
                if primitive.get("mode", 4) != 4:
                    continue
                attrs = primitive["attributes"]
                vertices = accessor(attrs["POSITION"]) @ transform[:3, :3].T + transform[:3, 3]
                indices = accessor(primitive["indices"]) if "indices" in primitive else np.arange(len(vertices))
                require(indices.dtype.kind == "u" or "indices" not in primitive, "無効な GLB 三角形インデックス")
                faces = indices.astype("<u4").reshape(-1, 3)
                require(np.isfinite(vertices).all() and faces.max() < len(vertices), "無効な GLB メッシュ")
                if np.linalg.det(transform[:3, :3]) < 0:
                    faces = faces[:, [0, 2, 1]]
                key, sample = material_texture(primitive.get("material", -1))
                texcoord = "TEXCOORD_" + str(sample.get("texCoord", 0) if sample else 0)
                uv = accessor(attrs[texcoord]).copy() if texcoord in attrs else np.zeros((len(vertices), 2))
                mapping = (sample or {}).get("extensions", {}).get("KHR_texture_transform", {})
                if mapping:
                    angle = mapping.get("rotation", 0)
                    uv = uv * mapping.get("scale", [1, 1]) @ np.array([[np.cos(angle), np.sin(angle)], [-np.sin(angle), np.cos(angle)]])
                    uv += mapping.get("offset", [0, 0])
                points = np.c_[vertices, uv].astype("<f4")
                if "COLOR_0" in attrs:
                    color = accessor(attrs["COLOR_0"])
                    rgb = np.where(color[:, :3] <= .0031308, 12.92*color[:, :3], 1.055*color[:, :3]**(1/2.4)-.055)
                    points = np.c_[points, rgb].astype("<f4")
                if not collision_only:
                    if fixture_labels is not None:
                        pending, owners_by_batch = fixture_labels
                        rows = pending.pop((index, primitive_index), None)
                        if rows is not None:
                            require(rows[-1, 0] < len(faces) and not contact, "KANTO fixture render ownership")
                            labels = np.zeros(len(faces), "<u4")
                            labels[rows[:, 0]] = rows[:, 1] + 1
                            owners_by_batch[len(batches)] = labels
                    batches.append((0, key, points, faces))
                if contact:
                    triangles = vertices[faces][:, :, [2, 1, 0]].astype("<f4")
                    normal = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
                    walls = np.abs(normal[:, 1]) < .45*np.linalg.norm(normal, axis=1)
                    if frs_contact in ("floor", "wall") and collision_only:
                        walls[:] = frs_contact == "wall"
                    elif contact == "wall":
                        triangles, walls = triangles[walls], walls[walls]
                    physics.append((triangles, walls, np.full(len(walls), contact == "asphalt", np.uint8)))
        for child in node.get("children", []):
            visit(child, transform)

    for root in roots:
        visit(root, placement)
    if fixture_labels is not None:
        require(not fixture_labels[0], "Unconsumed KANTO fixture ownership")
    if 0 not in textures:
        material_texture(-1)
    source = dict(assembly="editor-scene", packageSha256=hash_bytes(raw))
    # Classification extras are editor inspection metadata, never a physics input.
    manifest = dict(schema=1, assembly="editor-scene", position=[0, 0, 0])
    if material_names:
        manifest["materialNames"] = material_names

    def transform(vertices):
        return np.asarray(vertices[:, [0, 2, 1]] * [1, -1, 1], "<f4")

    contacts = tuple(np.concatenate(items) for items in zip(*physics)) if physics else None
    return batches, transform, textures, contacts, source, manifest
