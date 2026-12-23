"""Identify the original baked faces of KANTO's movable roadside fixtures."""
import argparse
import base64
from collections import Counter, defaultdict
from copy import copy
from hashlib import sha256
from itertools import permutations, product
import json
from pathlib import Path
import re
import shutil
import struct
from zipfile import ZIP_DEFLATED, ZipFile

import numpy as np

from kanto_lookdev import Glb


ROOT = 'KANTO_9tiles_codex/'
TILE = re.compile(r'KANTO_(X[357]-[579]_Y[246]-[468])\.zlworld')
POLYGON_ORDERS = tuple(permutations(range(3)))
NEIGHBOURS = tuple(product((0, -1, 1), repeat=3))
FAMILIES = {
    'rail': (42, [.065, .425, 2.50]), 'cabinet': (155, [.225, .71, .55]),
    'lamp': (68, [.095, 2.75, .10]), 'tree': (48, [.13, 1.95, .14]),
    'signal': (112, [.16, 3.10, .16]), 'bollard': (29, [.08, .46, .08]),
    'sign': (21, [.045, 1.47, .045]), 'bench': (64, [.90, .425, .27]),
    'cone': (5, [.19, .35, .19]),
    'medianfence': (45, [1.24, .55, .10]), 'waterbarrier': (90, [.99, .475, .20]),
    'rubberpost': (4, [.06, .41, .06]), 'barricade': (12, [.60, .43, .16]),
}
TYPES = {'ubox': 'cabinet', 'small1': 'tree', 'small2': 'tree', 'bollard': 'bollard',
         'bench': 'bench', 'cone': 'cone',
         'mfence': 'medianfence', 'wbaro': 'waterbarrier', 'wbarw': 'waterbarrier',
         'rpost': 'rubberpost', 'abarri': 'barricade',
         **dict.fromkeys(('lamp_s', 'lamp_a', 'lamp_m', 'lamp_g', 'lamp_k'), 'lamp'),
         **dict.fromkeys(('sgn30', 'sgn40', 'sgn50', 'sign_nop', 'sign_crs', 'sign_stp', 'sign_one'), 'sign')}


def get_family(kind):
    return 'signal' if kind == 'signal' or re.fullmatch(r'signal_\d', kind) else TYPES.get(kind)


def parts(glb, prefix):
    for i, node in enumerate(glb.doc['nodes']):
        if not prefix(node['name']) or 'mesh' not in node:
            continue
        for j, part in enumerate(glb.doc['meshes'][node['mesh']]['primitives']):
            pos = glb.array(part['attributes']['POSITION'])
            uv = glb.array(part['attributes']['TEXCOORD_0'])
            indices = glb.array(part['indices']).reshape(-1, 3)
            material = glb.doc['materials'][part['material']]['name']
            yield i, j, pos, uv, indices, material


def library_models(library, kinds):
    models = defaultdict(list)
    for index, _, vertices, uv, faces, material in parts(library, lambda n: n.split('__')[0] in kinds):
        kind = library.doc['nodes'][index]['name'].split('__')[0]
        models[kind].append(dict(material=material, vertices=np.c_[vertices, uv, np.ones((len(vertices), 4))].tolist(),
                                triangles=faces.tolist()))
    rail = [[-.0, 0., -2.5, 0., 1.], [0., 0., 2.5, 1., 1.], [0., .85, 2.5, 1., 0.], [0., .85, -2.5, 0., 0.]]
    models['rail-panel'].append(dict(material='guard', vertices=[v+[1., 1., 1., 1.] for v in rail], triangles=[[0, 1, 2], [0, 2, 3]]))
    if set(models) != (set(kinds) | {'rail-panel'}):
        raise ValueError('Some KANTO prototypes are absent from the source library')
    return models


def cell_key(points):
    q = np.floor(points/.02).astype(np.int64) + 1_000_000
    if q.min() < 1 or q.max() >= (1 << 21)-1:
        raise ValueError('KANTO triangle exceeds the matching grid')
    return q


def pack_cell(cell):
    return (cell[:, 0] << 42) | (cell[:, 1] << 21) | cell[:, 2]


def match(expected, actual):
    """Use triangle geometry and tolerance, never nearest placement alone."""
    buckets = pack_cell(cell_key(actual.mean(1)))
    order = buckets.argsort(kind='stable')
    keys = buckets[order]
    predicted = cell_key(expected.mean(1))
    best = np.full(len(expected), np.inf, dtype=np.float32)
    faces = np.full(len(expected), -1, dtype=np.int64)
    for delta in NEIGHBOURS:
        centre = pack_cell(predicted + delta)
        low, high = np.searchsorted(keys, centre, side='left'), np.searchsorted(keys, centre, side='right')
        for i in range(int((high-low).max(initial=0))):
            possible = np.flatnonzero(low+i < high)
            if not len(possible):
                continue
            actual_ids = order[low[possible]+i]
            a, b = actual[actual_ids], expected[possible]
            errors = np.full(len(a), np.inf, np.float32)
            for perm in POLYGON_ORDERS:
                errors = np.minimum(errors, np.max(np.abs(a-b[:, perm]), axis=(1, 2)))
            improve = errors < best[possible]
            best[possible[improve]] = errors[improve]
            faces[possible[improve]] = actual_ids[improve]
    return np.where(best < .009, faces, -1), best


def rotation(yaw):
    c, s = np.cos(yaw), np.sin(yaw)
    return np.array([[c, 0, -s], [0, 1, 0], [s, 0, c]])


def label_tile(glb, instance, rows, models, next_id):
    vertices = [np.asarray(accessor[part['attributes']['POSITION']]['min'])
                for mesh in glb.doc['meshes'] for part in mesh['primitives']
                for accessor in (glb.doc['accessors'],)]
    lows = np.min(vertices, axis=0)
    highs = np.max([glb.doc['accessors'][p['attributes']['POSITION']]['max']
                    for mesh in glb.doc['meshes'] for p in mesh['primitives']], axis=0)
    pivot = (lows + highs)/2
    pivot[1] = lows[1]
    translation = np.array(instance['p']) - pivot
    if (np.linalg.norm(translation)>.015 or instance['scale']!=1 or
            any(instance.get(key, 0) != 0 for key in ('rotation', 'pitch', 'roll'))):
        raise ValueError('KANTO fixture geometry no longer uses the authored placement')
    destinations, actual, rail_panels = defaultdict(list), defaultdict(list), []
    for node, primitive, pts, uv, indices, material in parts(glb, lambda name: name.startswith(('props_', 'signs_'))):
        tri = pts[indices]+translation
        first = sum(len(chunk) for chunk in actual[material]) if not destinations[material] else destinations[material][-1][3]
        actual[material].append(tri.astype('<f4'))
        destinations[material].append((node, primitive, first, first+len(tri)))
        if material == 'guard' and glb.doc['nodes'][node]['name'].startswith('props_'):
            rail_panels.extend(find_rail_panels(node, primitive, tri))
    arrays = {key: np.concatenate(a, axis=0) for key, a in actual.items()}
    predicted, expected_refs = defaultdict(list), defaultdict(list)
    candidates = []
    for row in rows:
        kind = row['type']
        if kind not in models or kind == 'rail-panel':
            continue
        ordinal = len(candidates)
        p, yaw, scale = np.asarray(row['p']), row['yaw'], row['scale']
        mat = rotation(yaw)*scale
        expected = 0
        for skin in models[kind]:
            material = skin['material']
            src = np.asarray(skin['vertices'], dtype=float)[:, :3]
            pts = (src@mat+p)[np.asarray(skin['triangles'])]
            predicted[material].append(pts.astype('<f4'))
            expected_refs[material].append(np.full(len(pts), ordinal, dtype='<u4'))
            expected += len(pts)
        candidates.append((kind, p.tolist(), yaw, [scale, scale, scale], expected))

    counts = np.zeros(len(candidates), dtype=int)
    pairs = defaultdict(list)
    max_error = 0.
    for material, predictions in predicted.items():
        if material not in arrays:
            continue
        wanted = np.concatenate(predictions)
        refs = np.concatenate(expected_refs[material])
        indices, error = match(wanted, arrays[material])
        hits = np.flatnonzero(indices >= 0)
        _, inverse, duplicates = np.unique(indices[hits], return_inverse=True, return_counts=True)
        unique = hits[duplicates[inverse] == 1]
        counts += np.bincount(refs[unique], minlength=len(counts))
        if len(unique):
            max_error = max(max_error, float(error[unique].max()))
        for node, primitive, first, last in destinations[material]:
            candidate_indices = indices[unique]
            within = unique[(candidate_indices >= first) & (candidate_indices < last)]
            if len(within):
                pairs[node, primitive].append(np.c_[indices[within]-first, refs[within]])
    retained = np.full(len(candidates), -1, dtype=int)
    records, rejected = [], Counter()
    rejected_examples = []
    for i, (kind, p, yaw, scale, count) in enumerate(candidates):
        if counts[i] == count:
            retained[i] = next_id+len(records)
            records.append([kind, p, yaw, scale])
        else:
            rejected[kind] += 1
            if len(rejected_examples)<24:
                rejected_examples.append([kind, p, int(counts[i]), count])
    mapped = defaultdict(list)
    for key, chunk in pairs.items():
        values = np.concatenate(chunk)
        owners = retained[values[:, 1]]
        keep = owners >= 0
        if keep.any():
            mapped[key].append(np.c_[values[keep, 0], owners[keep]])
    for node, primitive, faces, center, yaw, scale in rail_panels:
        ordinal = next_id+len(records)
        records.append(['rail-panel', center, yaw, scale])
        mapped[node, primitive].append(np.c_[faces, np.full(len(faces), ordinal)])
    report = dict(counts=dict(Counter(row[0] for row in records)), rejected=dict(rejected),
                  rejectedExamples=rejected_examples, maxVertexErrorMeters=max_error,
                  mappedTriangles=sum(sum(len(x) for x in values) for values in mapped.values()))
    buffer = bytearray(struct.pack('<I', len(mapped)))
    for (node, primitive), values in sorted(mapped.items()):
        table = np.concatenate(values).astype('<u4')
        sorted_rows = table[table[:, 0].argsort()]
        if np.any(np.diff(sorted_rows[:, 0])==0):
            raise ValueError('Multiple KANTO fixtures claimed the same baked triangle')
        buffer.extend(struct.pack('<III', node, primitive, len(sorted_rows)))
        buffer.extend(sorted_rows.tobytes())
    return records, bytes(buffer), report


def find_rail_panels(node, primitive, triangles):
    groups = defaultdict(list)
    for index, tri in enumerate(triangles):
        xz = np.unique(np.rint(tri[:, [0, 2]]*1000).astype(int), axis=0)
        height = np.ptp(tri[:, 1])
        if len(xz)!=2 or not .75 < height < .96:
            continue
        length = np.linalg.norm(xz[1]-xz[0])/1000
        if not .6 < length < 5.1:
            continue
        groups[tuple(xz.ravel())].append(index)
    for faces in groups.values():
        if len(faces)!=2:
            continue
        points = np.unique(triangles[faces].reshape(-1, 3), axis=0)
        if len(points)!=4:
            continue
        # Both panel feet and both tops may follow the sidewalk grade.
        lower=points[points[:, 1].argsort()[:2]]
        lower=lower[lower[:, 2].argsort()] if abs(float(lower[0,2]-lower[1,2]))>.001 else lower[lower[:, 0].argsort()]
        edge=lower[1]-lower[0]
        center=lower.mean(0)
        yaw=np.arctan2(edge[0],edge[2])
        yield node, primitive, faces, center.tolist(), float(yaw), [1., 1., float(np.linalg.norm(edge[[0,2]])/5)]


def catalogue_json(catalog):
    """Keep editor-facing settings and placement rows addressable in a text editor."""
    metadata = {key: catalog[key] for key in ("schema", "physics", "families", "tiles")}
    out = json.dumps(metadata, ensure_ascii=False, indent=2)[:-2] + ',\n  "models": {\n'
    models = (f'    {json.dumps(name)}: {json.dumps(parts,separators=(",",":"))}'
              for name, parts in sorted(catalog["models"].items()))
    rows = (f'    {json.dumps(row,separators=(",",":"))}' for row in catalog["props"])
    return out + ',\n'.join(models) + '\n  },\n  "props": [\n' + ',\n'.join(rows) + '\n  ]\n}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('world', type=Path)
    parser.add_argument('lookdev', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--tiles', type=Path, help='Directory containing the nine current .zlworld files')
    parser.add_argument('--materials', type=Path, help='Current material ZIP, usually the same as the world ZIP')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    tile_dir = args.tiles or args.lookdev/'Tiles'
    tiles = sorted(f for f in tile_dir.glob('*.zlworld') if TILE.fullmatch(f.name))
    if len(tiles)!=9:
        raise ValueError('Expected all nine revised KANTO source tiles')
    with ZipFile(args.world) as world:
        placements = json.loads(world.read(ROOT+'data/instances.json'))
        previous = ROOT+'data/movable-props.json'
        physics = json.loads(world.read(previous))['physics'] if previous in world.namelist() else FAMILIES
        kinds = sorted({row['type'] for rows in placements.values() for row in rows if get_family(row['type'])})
        models = library_models(Glb(world.read(ROOT+'props/props_library.glb')), kinds)
    catalog = dict(schema=2, models=models, families={**{k:get_family(k) for k in kinds},'rail-panel':'rail'},
                   physics=physics, tiles={}, props=[])
    report = {}
    materials = args.materials or args.lookdev/'KANTO-Lookdev-Materials.zip'
    destination = args.output/'KANTO-World-Fixtures-Materials.zip'
    if destination.resolve() in (args.world.resolve(), materials.resolve()):
        raise ValueError('Write the rebuilt catalogue to a separate directory')
    with ZipFile(materials) as source, \
         ZipFile(destination,'w',compression=ZIP_DEFLATED,compresslevel=3) as archive:
        for item in source.infolist():
            if (item.filename in {ROOT+'data/movable-props.json', ROOT+'data/fixture-matching-report.json'} or
                    item.filename.startswith(ROOT+'data/fixture-owners/')):
                continue
            with source.open(item) as src, archive.open(copy(item),'w') as dst:
                shutil.copyfileobj(src,dst)
        for tile in tiles:
            with ZipFile(tile) as project:
                scene=json.loads(project.read('scene.json'))
            instance=next(o for o in scene['objects'] if o['type'].endswith('04_signs_props'))
            raw=base64.b64decode(scene['models'][instance['type']]['data'],validate=True)
            records, owners, checked=label_tile(Glb(raw),instance,placements[TILE.fullmatch(tile.name)[1]],models,len(catalog['props']))
            name=f'data/fixture-owners/{tile.stem}.bin'
            archive.writestr(ROOT+name,owners)
            catalog['tiles'][tile.name]=dict(
                sha256=sha256(raw).hexdigest(), ownerTable=name, instance=instance['id'],
                placement={key: instance.get(key, 0) for key in ('p', 'scale', 'rotation', 'pitch', 'roll')})
            catalog['props'].extend(records)
            report[tile.name]=checked
            print(tile.name,len(records),'mapped faces',checked['mappedTriangles'],'unmatched',checked['rejected'],flush=True)
        archive.writestr(ROOT+'data/movable-props.json',catalogue_json(catalog))
        archive.writestr(ROOT+'data/fixture-matching-report.json',json.dumps(report,indent=2))
    (args.output/'matching-report.json').write_text(json.dumps(report,indent=2),encoding='utf8')
    print('Total KANTO fixtures:',len(catalog['props']),flush=True)


if __name__=='__main__':
    main()
