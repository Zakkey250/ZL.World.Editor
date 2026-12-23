"""Compile opt-in KANTO fixtures onto the stock MW smackable runtime."""
import json
import mmap
import re
import struct
from zipfile import ZipFile

import numpy as np

from bayview_environment import geometry, quaternion
from mw_attribute_hash import attribute_hash
from prop_attributes import append_profiles
from stock_rockport import aligned, chunk, chunks, native_models, stock_templates, word, write_native_models


CONFIG = 'data/movable-props.json'
DONOR_ASSET = 0x984BBC25
DONOR_MODEL = 0xE5BF4D79
DONOR_PROFILE = 'news_box'
PHYSICS_AXES = np.eye(3)[:, [2, 1, 0]]


def fixture_config(materials):
    with ZipFile(materials.path) as archive:
        path = materials.root + CONFIG
        if path not in archive.namelist():
            return None
        if archive.getinfo(path).file_size > 16 << 20:
            raise ValueError('Oversized KANTO fixture catalogue')
        config = json.loads(archive.read(path))
    if config.get('schema') == 1 and 0 < len(config['props']) <= 64:
        return config['props']
    if (config.get('schema') == 2 and 0 < len(config['props']) <= 100000 and
            len(config['tiles']) == 9 and 0 < len(config['models']) <= 64):
        return config
    raise ValueError('Invalid KANTO fixture catalogue')


def fixture_owners(materials, tile, count):
    with ZipFile(materials.path) as archive:
        path = materials.root + tile["ownerTable"]
        if not tile["ownerTable"].startswith("data/fixture-owners/") or archive.getinfo(path).file_size > 16 << 20:
            raise ValueError("Invalid KANTO ownership table")
        raw = archive.read(path)
    groups, = struct.unpack_from("<I", raw)
    result, offset = {}, 4
    for _ in range(groups):
        node, primitive, size = struct.unpack_from("<III", raw, offset)
        offset += 12
        labels = np.frombuffer(raw, "<u4", size*2, offset).reshape(-1, 2)
        offset += size*8
        if (not size or (node, primitive) in result or labels[:, 1].max() >= count or
                np.any(labels[1:, 0] <= labels[:-1, 0])):
            raise ValueError("Invalid KANTO triangle ownership")
        result[node, primitive] = labels
    if offset != len(raw):
        raise ValueError("Trailing data in KANTO ownership table")
    return result


def pack_fixture_ranges(ranges, count):
    rows = np.frombuffer(ranges, "<u4").reshape(-1, 6)
    ordered = rows[rows[:, 0].argsort(kind="stable")]
    sizes = np.bincount(ordered[:, 0], minlength=count)
    if len(sizes) != count or not sizes.all():
        raise ValueError("Some KANTO fixtures have no compiled bake")
    offsets = np.r_[0, sizes.cumsum()].astype("<u4")
    return struct.pack("<III", 1, count, len(rows)) + offsets.tobytes() + ordered[:, 1:].tobytes()


def stock_donor(layout):
    master = layout.read_bytes()
    shape = []
    shape_keys = set()
    for tag, _, start, end in chunks(master):
        if tag != 0x8003b900:
            continue
        for sub, _, begin, stop in chunks(master, start, end):
            if sub != 0x3b901:
                continue
            begin = aligned(begin, 16)
            key = word(master, begin)
            shape_keys.add(key)
            if key == DONOR_ASSET and stop - begin == 80:
                shape.append(master[begin:stop])
    if len(shape) != 1 or word(shape[0], 4) != 1 or struct.unpack_from('<H', shape[0], 46)[0] != 0xffff:
        raise ValueError('Stock MW single-box fixture donor is unavailable')
    with layout.with_name('STREAML2RA.BUN').open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as mapped:
        rows = list(chunks(mapped))
        choices = stock_templates(mapped, rows).get((DONOR_ASSET, DONOR_ASSET, attribute_hash(DONOR_PROFILE), DONOR_MODEL), {})
        if set(choices) != {0}:
            raise ValueError('Stock MW rigid fixture placement donor differs')
        models, header = native_models(mapped, rows, {DONOR_MODEL})
    native = write_native_models(models, header, b'ZL_KANTO_FIXTURE_PROTOTYPES')
    return choices[0], shape[0], shape_keys, native


def typed_table(magic, rows):
    return struct.pack('<II', magic, len(rows)) + b''.join(rows)


def fixture_assets(materials, config, layout, register):
    if isinstance(config, dict):
        return world_fixture_assets(materials, config, layout, register)
    donor, box, occupied, model_bank = stock_donor(layout)
    poses, visuals, models, trees, parameters, templates, keys = ([] for _ in range(7))
    hulls = bytearray()
    profiles = {}
    for index, prop in enumerate(config):
        name = prop['name']
        position, half = np.asarray(prop['position'], float), np.asarray(prop['halfSize'], float)
        yaw, mass = float(prop['yaw']), float(prop['mass'])
        if (not re.fullmatch(r'[a-z][a-z-]{0,39}', name) or position.shape != (3,) or half.shape != (3,) or
                not np.isfinite([*position, *half, yaw, mass]).all() or max(abs(position)) > 30000 or
                min(half) < .03 or max(half) > 8 or not 1 <= mass <= 500 or not 1 <= len(prop['parts']) <= 16):
            raise ValueError(f'Invalid KANTO fixture {name}')
        native_name = 'zl_kt_' + name.replace('-', '_')
        asset, model = attribute_hash(native_name + '_bound'), attribute_hash(native_name + '_skin')
        if asset in occupied or native_name in profiles or not asset or not model:
            raise ValueError(f'Duplicate KANTO fixture {name}')
        occupied.add(asset)
        bounds = bytearray(box)
        native_half = half @ PHYSICS_AXES
        struct.pack_into('<I', bounds, 0, asset)
        struct.pack_into('<3h', bounds, 32, *(native_half * 1000).round().astype(int))
        # Body and renderer use the same origin at the centre of the box.
        struct.pack_into('<3h', bounds, 40, 0, 0, 0)
        struct.pack_into('<f', bounds, 48, float(np.linalg.norm(native_half)))
        pad = (-(16 + len(hulls))) % 16
        hulls.extend(chunk(0x3b901, b'\x11' * pad + bounds))
        trees.append(struct.pack('<8I', asset, 24, DONOR_MODEL, 1, 0x9756df79, DONOR_MODEL, 0, 0xff00))
        parameters.append(struct.pack('<I64s', asset, DONOR_PROFILE.encode()))
        record = bytearray(donor)
        struct.pack_into('<II', record, 32, asset, asset)
        templates.append(bytes(28) + record[28:])

        c, s = np.cos(yaw), np.sin(yaw)
        transfer = np.array([[c, 0, -s], [0, 1, 0], [s, 0, c]])
        rotation = PHYSICS_AXES @ transfer @ PHYSICS_AXES
        center = (position + [0, half[1], 0]) @ PHYSICS_AXES
        poses.append(struct.pack('<I7f', index, *quaternion(rotation), *center))
        skin = np.eye(4)
        skin[3, :3] = [position[0], -position[2], position[1]]
        visuals.append(struct.pack('<II16f', index, model, *skin.ravel()))
        profiles[native_name] = dict(parent=DONOR_PROFILE, mass=mass, moment=[.65, .65, .65], simplify=False)
        keys.append(struct.pack('<I', attribute_hash(native_name)))

        batches, aliases = [], {}
        for slot, part in enumerate(prop['parts'], 1):
            material = part['material']
            v, tri = np.asarray(part['vertices'], dtype=float), np.asarray(part['triangles'], dtype='<i8')
            if (not materials.has(material) or v.ndim != 2 or v.shape[1] != 9 or not 3 <= len(v) <= 4096 or
                    tri.ndim != 2 or tri.shape[1] != 3 or not 1 <= len(tri) <= 8192 or not np.isfinite(v).all() or
                    tri.min() < 0 or tri.max() >= len(v) or np.max(np.abs(v[:, :3] - position)) > 25):
                raise ValueError(f'Invalid KANTO fixture geometry {name}')
            aliases[slot] = materials.register(material, register)
            v[:, :3] -= position
            batches.append((0, slot, v.astype('<f4'), tri))
        mesh, _ = geometry(batches, {0: 0, **aliases})
        models.append(struct.pack('<I', model) + mesh)

    vault = (layout.parent.parent / 'GLOBAL/attributes.bin').read_bytes()
    return {
        (61, 'native/kanto-prop-config'): struct.pack('<II', 1, len(config)),
        (61, 'native/prop-models'): model_bank,
        (61, 'native/prop-convex'): chunk(0x8003b900, hulls),
        (61, 'native/prop-hierarchies'): typed_table(0x31485057, trees),
        (61, 'native/prop-parameters'): typed_table(0x32505057, parameters),
        (61, 'native/prop-placements'): typed_table(0x31504d57, templates),
        (61, 'native/bayview-prop-placements'): typed_table(0x50554354, poses),
        (61, 'native/bayview-prop-visuals'): typed_table(0x31534355, visuals),
        (61, 'native/bayview-prop-attributes'): typed_table(1, keys),
        (51, 'environment/bayview-models'): typed_table(1, models),
        (51, 'environment/bayview-motions'): typed_table(1, []),
        (62, 'native-vault/prop-attributes.bin'): append_profiles(vault, profiles),
    }


def world_fixture_assets(materials, config, layout, register):
    donor, box, occupied, model_bank = stock_donor(layout)
    hulls, trees, parameters, templates = bytearray(), [], [], []
    profiles, model_ids, models, template_ids = {}, {}, [], {}
    axes = np.asarray([[1, 0, 0], [0, 0, 1], [0, -1, 0]])
    for name, parts in sorted(config["models"].items()):
        if not re.fullmatch(r"[a-z][a-z0-9_-]{0,39}", name) or not 0 < len(parts) <= 16:
            raise ValueError("Invalid KANTO fixture model")
        model = attribute_hash("zl_kt_w_skin_" + name)
        if not model or model in model_ids.values():
            raise ValueError("Duplicate KANTO fixture model")
        model_ids[name] = model
        batches, aliases = [], {0: 0}
        for slot, part in enumerate(parts, 1):
            v = np.asarray(part["vertices"], "<f4")
            faces = np.asarray(part["triangles"], "<i8")
            material = part["material"]
            if (not materials.has(material) or v.ndim != 2 or v.shape[1] != 9 or not 3 <= len(v) <= 4096 or
                    faces.ndim != 2 or faces.shape[1] != 3 or not 1 <= len(faces) <= 8192 or
                    not np.isfinite(v).all() or faces.min() < 0 or faces.max() >= len(v) or
                    np.max(np.abs(v[:, :3])) > 25):
                raise ValueError(f"Invalid KANTO fixture geometry {name}")
            batches.append((0, slot, v, faces))
            aliases[slot] = materials.register(material, register)
        mesh, _ = geometry(batches, aliases)
        models.append(struct.pack("<I", model) + mesh)
    for family, (mass, half) in config["physics"].items():
        if (not re.fullmatch(r"[a-z]{1,20}", family) or not 1 <= mass <= 500 or len(half) != 3 or
                not np.isfinite(half).all() or not .025 <= min(half) <= max(half) <= 8):
            raise ValueError("Invalid KANTO fixture physics family")
        profiles["zl_kt_w_" + family] = dict(parent=DONOR_PROFILE, mass=mass, moment=[.65, .65, .65], simplify=False)
    poses, visuals, keys = [], [], []
    for index, (name, position, yaw, scale) in enumerate(config["props"]):
        family = config["families"][name]
        position, scale = np.asarray(position, float), np.asarray(scale, float)
        if (position.shape != (3,) or scale.shape != (3,) or not np.isfinite([*position, *scale, yaw]).all() or
                np.max(np.abs(position)) > 30000 or not 0 < min(scale) <= max(scale) <= 5):
            raise ValueError(f"Invalid KANTO fixture placement {index}")
        half = np.maximum(2, np.rint(np.asarray(config["physics"][family][1]) * scale / .02)).astype(int)
        native_mm = tuple(half[::-1]*20)
        prototype = family, native_mm
        if prototype not in template_ids:
            asset = attribute_hash("zl_kt_w_box_" + family + "_" + "_".join(map(str, native_mm)))
            if not asset or asset in occupied or len(templates) >= 4096 or max(native_mm) > 30000:
                raise ValueError("KANTO fixture box template limit or duplicate")
            occupied.add(asset)
            bounds = bytearray(box)
            struct.pack_into("<I", bounds, 0, asset)
            struct.pack_into("<3h", bounds, 32, *native_mm)
            struct.pack_into("<3h", bounds, 40, 0, 0, 0)
            struct.pack_into("<f", bounds, 48, float(np.linalg.norm(native_mm))*.001)
            pad = (-(16 + len(hulls))) % 16
            hulls.extend(chunk(0x3b901, b"\x11"*pad + bounds))
            trees.append(struct.pack("<8I", asset, 24, DONOR_MODEL, 1, 0x9756df79, DONOR_MODEL, 0, 0xff00))
            parameters.append(struct.pack("<I64s", asset, DONOR_PROFILE.encode()))
            record = bytearray(donor)
            struct.pack_into("<II", record, 32, asset, asset)
            template_ids[prototype] = len(templates)
            templates.append(bytes(28) + record[28:])
        c, s = np.cos(yaw), np.sin(yaw)
        rotation = np.array([[c, 0, -s], [0, 1, 0], [s, 0, c]])
        center = (position + [0, half[1]*.02, 0]) @ PHYSICS_AXES
        poses.append(struct.pack("<I7f", template_ids[prototype], *quaternion(PHYSICS_AXES @ rotation @ PHYSICS_AXES), *center))
        skin = np.eye(4)
        skin[:3, :3] = axes.T @ np.diag(scale) @ rotation @ axes
        skin[3, :3] = position @ axes
        visuals.append(struct.pack("<II16f", index, model_ids[name], *skin.ravel()))
        keys.append(struct.pack("<I", attribute_hash("zl_kt_w_" + family)))
    vault = (layout.parent.parent / "GLOBAL/attributes.bin").read_bytes()
    return {
        (61, "native/kanto-prop-config"): struct.pack("<II", 2, len(poses)),
        (61, "native/prop-models"): model_bank,
        (61, "native/prop-convex"): chunk(0x8003b900, hulls),
        (61, "native/prop-hierarchies"): typed_table(0x31485057, trees),
        (61, "native/prop-parameters"): typed_table(0x32505057, parameters),
        (61, "native/prop-placements"): typed_table(0x31504d57, templates),
        (61, "native/bayview-prop-placements"): typed_table(0x50554354, poses),
        (61, "native/bayview-prop-visuals"): typed_table(0x31534355, visuals),
        (61, "native/bayview-prop-attributes"): typed_table(1, keys),
        (51, "environment/bayview-models"): typed_table(1, models),
        (51, "environment/bayview-motions"): typed_table(1, []),
        (62, "native-vault/prop-attributes.bin"): append_profiles(vault, profiles),
    }
