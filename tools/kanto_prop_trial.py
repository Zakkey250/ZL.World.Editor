"""Separate five existing KANTO fixtures from a baked MapNG tile for MW physics."""
import argparse
import base64
from collections import defaultdict
from copy import copy
import itertools
import json
from pathlib import Path
import shutil
from zipfile import ZIP_DEFLATED, ZipFile

import numpy as np

from kanto_lookdev import Glb


TILE = 'X5-7_Y4-6'
ANCHOR = np.array([-2688., 4.5, 2373.])
PART_ORDER = tuple(itertools.permutations(range(3)))
TRIAL = {
    'ubox': ('utility-cabinet', 155, [.225, .71, .55]),
    'lamp_s': ('streetlight', 68, [.095, 2.75, .10]),
    'small1': ('small-tree', 48, [.13, 1.95, .14]),
    'signal_0': ('traffic-signal', 112, [.16, 3.10, .16]),
    'bollard': ('steel-bollard', 29, [.08, .46, .08]),
    'sgn50': ('road-sign', 21, [.045, 1.47, .045]),
    'bench': ('bench', 64, [.90, .425, .27]),
    'cone': ('traffic-cone', 5, [.19, .35, .19]),
}


def orientation(yaw):
    c, s = np.cos(yaw), np.sin(yaw)
    return np.array([[c, 0, -s], [0, 1, 0], [s, 0, c]])


def geometry(glb, node):
    mesh = glb.doc['meshes'][node['mesh']]
    for primitive in mesh['primitives']:
        attributes = primitive['attributes']
        position = glb.array(attributes['POSITION'])
        triangles = glb.array(primitive['indices']).reshape(-1, 3)
        material = glb.doc['materials'][primitive['material']]['name']
        yield primitive, position, triangles, material


def matching_triangles(positions, indices, expected):
    actual = positions[indices]
    low, high = expected.min((0, 1)) - .003, expected.max((0, 1)) + .003
    near = np.flatnonzero(np.all((actual >= low) & (actual <= high), axis=(1, 2)))
    matches = []
    for triangle in expected:
        # Compare the three authored vertices, including their order-independent
        # correspondence. Centroid proximity alone can select an adjacent prop.
        candidates = actual[near]
        hits = np.zeros(len(near), dtype=bool)
        for order in PART_ORDER:
            hits |= np.max(np.abs(candidates - triangle[list(order)]), axis=(1, 2)) < .0025
        matches.append(near[hits].tolist())
    return matches


def separate(tile, library, rows, destination):
    with ZipFile(tile) as archive:
        project = json.loads(archive.read('scene.json'))
        fixture = next(obj for obj in project['objects'] if obj['type'].endswith('04_signs_props'))
        glb = Glb(base64.b64decode(project['models'][fixture['type']]['data']))
        sources = defaultdict(list)
        for node in glb.doc['nodes']:
            if not node['name'].startswith(('props_', 'signs_')) or 'extras' in node:
                continue
            for primitive, pts, indices, mat in geometry(glb, node):
                sources[mat].append((node['name'], primitive, pts, indices))
        positions = [pts for node in glb.doc['nodes'] for _, pts, _, _ in geometry(glb, node)]
        low = np.min([p.min(0) for p in positions], axis=0)
        high = np.max([p.max(0) for p in positions], axis=0)
        pivot = (low + high) / 2
        pivot[1] = low[1]
        shift = np.asarray(fixture['p']) - pivot
        if np.linalg.norm(shift) > .01 or fixture['scale'] != 1 or fixture['rotation'] != 0:
            raise ValueError('Unexpected KANTO tile placement')

        taken = {}
        result = []

        def add_patch(parts, source, selected):
            _, primitive, pts, triangles = source
            selected = np.array(sorted(selected), dtype=int)
            entry = taken.setdefault(id(primitive), (primitive, triangles, set()))
            if not len(selected) or set(selected) & entry[2]:
                raise ValueError('KANTO movable patch overlaps another object')
            entry[2].update(selected)
            vertex_ids, new_indices = np.unique(triangles[selected].ravel(), return_inverse=True)
            attributes = primitive['attributes']
            uv = glb.array(attributes['TEXCOORD_0'])[vertex_ids]
            vertices = np.c_[pts[vertex_ids] + shift, uv, np.ones((len(vertex_ids), 4))]
            if 'COLOR_0' in attributes:
                colors = glb.array(attributes['COLOR_0'])[vertex_ids]
                rgb = colors[:, :3].astype(float) / (np.iinfo(colors.dtype).max if colors.dtype.kind == 'u' else 1)
                vertices[:, 5:8] = np.where(rgb <= .0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - .055)
            material = glb.doc['materials'][primitive['material']]['name']
            parts.append(dict(material=material, vertices=vertices.tolist(), triangles=new_indices.reshape(-1, 3).tolist()))

        for kind, (label, mass, half_size) in TRIAL.items():
            row = min((row for row in rows if row['type'] == kind),
                      key=lambda row: np.linalg.norm(np.asarray(row['p']) - ANCHOR))
            parts = []
            p, yaw = np.asarray(row['p']), row['yaw']
            for donor in library.doc['nodes']:
                if donor['name'].split('__')[0] != kind:
                    continue
                for _, local, faces, material in geometry(library, donor):
                    expected = (local[faces] * row['scale']) @ orientation(yaw) + p
                    hit = []
                    for source in sources[material]:
                        _, _, vertices, triangles = source
                        matches = matching_triangles(vertices + shift, triangles, expected)
                        if all(matches):
                            indices = {i for group in matches for i in group}
                            if len(indices) != len(expected):
                                raise ValueError(f'{kind}: ambiguous duplicate source triangles')
                            hit.append((source, indices))
                    if len(hit) != 1:
                        raise ValueError(f'{kind}: expected one source mesh for {material}, found {len(hit)}')
                    add_patch(parts, *hit[0])
            if not parts:
                raise ValueError(f'{kind}: no meshes transferred')
            result.append(dict(name=label, source=kind, position=p.tolist(), yaw=yaw, mass=mass,
                               halfSize=half_size, parts=parts))

        railing = next(source for source in sources['guard'] if source[0] == 'props_S2122__guard')
        _, _, verts, triangles = railing
        nearby = verts[triangles] + shift
        centres = nearby.mean(1)
        picked = np.flatnonzero((np.abs(centres[:, 0] + 2685.386) < .07) &
                               (centres[:, 2] > 2369) & (centres[:, 2] < 2373))
        if len(picked) != 2:
            raise ValueError('Expected exactly two triangles in the selected railing panel')
        corners = nearby[picked].reshape(-1, 3)
        bottom = np.unique(corners[corners[:, 1] < 4.5], axis=0)
        bottom = bottom[bottom[:, 2].argsort()]
        length = np.linalg.norm(bottom[1, [0, 2]] - bottom[0, [0, 2]])
        if len(bottom) != 2 or not 4.95 < length < 5.05:
            raise ValueError('Unexpected KANTO railing geometry')
        centre = bottom.mean(0)
        yaw = np.arctan2(bottom[1, 0] - bottom[0, 0], bottom[1, 2] - bottom[0, 2])
        parts = []
        add_patch(parts, railing, picked)
        result.append(dict(name='steel-railing', source=railing[0], position=centre.tolist(), yaw=float(yaw),
                           mass=42, halfSize=[.065, .425, float(length / 2)], parts=parts))

        for primitive, triangles, removed in [(p, t.copy(), r) for p, t, r in taken.values()]:
            keep = np.ones(len(triangles), dtype=bool)
            keep[list(removed)] = False
            primitive['indices'] = glb.add_array(triangles[keep].astype('<u4').ravel(), 'SCALAR', 5125, 34963)
        project['models'][fixture['type']]['data'] = base64.b64encode(glb.encode()).decode('ascii')
        scene = json.dumps(project, ensure_ascii=False, separators=(',', ':')).encode()
        if len(scene) > 128 << 20:
            raise ValueError('Modified MapNG scene exceeds 128 MiB')
        with ZipFile(destination, 'w', compression=ZIP_DEFLATED, compresslevel=3) as written:
            written.writestr('scene.json', scene)
            for entry in archive.infolist():
                if entry.filename != 'scene.json':
                    written.writestr(copy(entry), archive.read(entry))
        return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('world', type=Path)
    p.add_argument('lookdev', type=Path)
    p.add_argument('output', type=Path)
    a = p.parse_args()
    a.output.mkdir(parents=True, exist_ok=True)
    source = a.lookdev / 'Tiles' / f'KANTO_{TILE}.zlworld'
    with ZipFile(a.world) as archive:
        library = Glb(archive.read('KANTO_9tiles_codex/props/props_library.glb'))
        rows = json.loads(archive.read('KANTO_9tiles_codex/data/instances.json'))[TILE]
    fixtures = separate(source, library, rows, a.output / source.name)
    config = dict(schema=1, props=fixtures)
    with ZipFile(a.lookdev / 'KANTO-Lookdev-Materials.zip') as original:
        with ZipFile(a.output / 'KANTO-Props-Materials.zip', 'w', compression=ZIP_DEFLATED, compresslevel=3) as written:
            for info in original.infolist():
                with original.open(info) as data, written.open(copy(info), 'w') as target:
                    shutil.copyfileobj(data, target)
            written.writestr('KANTO_9tiles_codex/data/movable-props.json', json.dumps(config, separators=(',', ':')))
    (a.output / 'fixtures.json').write_text(json.dumps([
        dict({k: v for k, v in row.items() if k != 'parts'},
             removedTriangles=sum(len(part['triangles']) for part in row['parts'])) for row in fixtures], indent=2))


if __name__ == '__main__':
    main()
