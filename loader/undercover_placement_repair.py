"""Remove standalone Undercover LODs that were never placed by scenery records."""

import argparse
from collections import Counter, defaultdict
from contextlib import closing
import json
import os
from pathlib import Path
import shutil
import struct
from tempfile import TemporaryDirectory
import time

import numpy as np

from bundle import Reader, Writer, canonical
from rc7_bridge_scenery import VERTEX, draw_rows, write_page
from source_ir import Container, scene
from tri_city_bay import place_points
from undercover_barrier_layers import copy_asset, keys, native_faces, raw_texture, shadow_faces
from undercover_layer_rules import barrier_mask
from undercover_mw_junction import (
    AUTHORED_SCENERY, SOURCE_SECTION_OFFSET, asset_key, bounds, digest, json_file,
    mesh_batches, mounted_location, textures,
)


LAYERS = ('Terrain', 'Roads', 'Buildings', 'Props', 'Plants', 'Signs', 'Water', 'Backdrop',
          'Shadows', 'RaceBarriers', 'PlacementGround', 'BarrierWalls', 'AssetLibrary',
          'TunnelRoof', 'RoadMarkings', 'BaseTerrain')


def scenery_lods(ir):
    models = Container(ir, 'models')
    scenes = Container(ir, 'scenes')
    available = {int(key.split('/')[0], 16) for key in models.entries}
    primary, selected, lod_only = set(), set(), set()
    for key in scenes.entries:
        parsed = scene(scenes.get(key), info_index_offset=30)
        for offset in range(0, len(parsed['instances']), 96):
            info, = struct.unpack_from('<h', parsed['instances'], offset + 30)
            lods = struct.unpack_from('<4I', parsed['infos'], info * 72 + 24)
            primary.add(lods[0])
            preferred = next((lod for lod in lods if lod in available), None)
            if preferred is None:
                continue
            selected.add(preferred)
            lod_only.update(lod for lod in lods[lods.index(preferred) + 1:] if lod)
    return lod_only - primary - selected


def remove_ranges(mesh, lod_only):
    selected = defaultdict(list)
    models = Counter()
    for run in json_file(mesh.with_suffix('.models.json')):
        if run['Model'] not in lod_only or run['Layer'] in ('PlacementGround', 'AssetLibrary'):
            continue
        layer = LAYERS.index(run['Layer'])
        start, count = run['FirstFace'], run['Faces']
        selected[layer, run['Texture']].append((start, start + count))
        models[run['Name']] += count
    return selected, models


def coincident_batches(mesh, placement, ranges, positive, negative):
    overlaps = {raw: points & negative[raw] for raw, points in positive.items() if points & negative[raw]}
    batches = defaultdict(list)
    if not overlaps:
        return overlaps, batches
    for layer, raw, vertices, indices in mesh_batches(mesh):
        if raw not in overlaps or layer == 10 or not len(indices):
            continue
        faces = np.empty(indices.shape, dtype=VERTEX)
        faces['p'] = place_points(vertices[:, [0, 2, 1]] * [1, -1, 1], placement).astype('<f4')[indices]
        faces['uv'] = vertices[:, 3:5][indices]
        triangle_keys = keys(faces)
        lod = barrier_mask(ranges, layer, raw, len(faces))
        coincident = np.fromiter((key in overlaps[raw] for key in triangle_keys), bool, len(faces))
        if not coincident.any():
            continue
        ordinal = np.arange(len(faces))
        batches[raw].append((layer, faces, ordinal, lod, coincident))
        # A previous repair removed the uniquely positioned LOD faces and
        # retained the coincident ones in their original relative order.
        retained = np.fromiter((key not in positive[raw] or key in negative[raw] for key in triangle_keys),
                               bool, len(faces))
        if not retained.all():
            batches[raw].append((layer, faces[retained], ordinal[retained], lod[retained], coincident[retained]))
        placed = ~lod
        if (retained & lod).any():
            batches[raw].append((layer, faces[placed], ordinal[placed], lod[placed], coincident[placed]))
    return overlaps, batches


def filter_page(page, mesh, ranges, placement, material_sources, coincident_only=False):
    positive, negative, counts, _, _, _ = native_faces(mesh, placement, ranges, skip_layers=(10,))
    overlaps, batches = coincident_batches(mesh, placement, ranges, positive, negative)
    rows, removed = [], Counter()
    removed_shadows = Counter()
    matches, uncertain = [], 0
    for draw, (material, owner, order, light, faces) in enumerate(draw_rows(page)):
        raw = material_sources.get(material)
        if owner != AUTHORED_SCENERY and raw in positive and positive[raw]:
            candidates, other = positive[raw], negative[raw]
            triangle_keys = keys(faces)
            mask = np.zeros(len(faces), dtype=bool)
            if not coincident_only:
                mask = np.fromiter((k in candidates and k not in other for k in triangle_keys), bool, len(faces))
            if raw in overlaps:
                observed = sum(key in overlaps[raw] for key in triangle_keys)
                if observed:
                    matching = [(layer, ids, lod, coincident) for layer, source, ids, lod, coincident in batches[raw]
                                if np.array_equal(faces['p'], source['p']) and np.array_equal(faces['uv'], source['uv'])]
                    if len(matching) == 1:
                        layer, ids, lod, coincident = matching[0]
                        mask |= lod & coincident
                        matches.append(dict(draw=draw, nativeLayer=LAYERS[layer], nativeTexture=f'{raw:08x}',
                                            removedNativeFaces=ids[lod & coincident].tolist(),
                                            retainedNativeFaces=ids[~lod & coincident].tolist()))
                    else:
                        uncertain += observed
            count = int(mask.sum())
            if count:
                removed[raw] += count
                if owner != 0xFFFFFFFF:
                    removed_shadows.update((owner, f.tobytes()) for f in faces['p'][mask].reshape(-1, 9))
                faces = faces[~mask]
        if len(faces):
            rows.append((material, owner, order, light, faces))
    missing = uncertain if coincident_only else sum(max(0, count - removed[raw]) for raw, count in counts.items())
    return rows, removed.total(), missing, removed_shadows, matches


def rebuild(city, base, sources, lod_only, destination, scratch, repacker, coincident_only=False):
    symbols = json_file(city.root / 'L5RA.symbols.json')
    placement = json.loads(city.read(1, 'world-definition'))
    bank = city.read(11, 'effective-materials')
    material_sources = {key: raw_texture(asset['metadata']) for reader in (base, city)
                        for key, (_, asset) in textures(reader).items()}
    material_sources[0] = 0
    details, changes = {}, {}
    counts = Counter()
    for identity, asset in city.assets.items():
        if asset['kind'] != 21:
            continue
        section = asset['metadata']['sourceSection']
        counts['scannedPages'] += 1
        if section not in sources:
            # These pages were produced by the legacy placement converter. It
            # emits scene placements and never falls back to model header pivots.
            counts['legacyPages'] += 1
            continue
        mesh = sources[section]
        ranges, models = remove_ranges(mesh, lod_only)
        if not ranges:
            continue
        original = city.read_id(identity)
        rows, removed, missing, removed_shadows, matches = filter_page(
            original, mesh, ranges, placement, material_sources, coincident_only)
        detail = dict(sourceFaces=models.total(), removedFaces=removed, unmatchedFaces=missing,
                      models=models)
        if matches:
            detail['coincidentDraws'] = matches
            counts['coincidentLodFacesRemoved'] += sum(len(match['removedNativeFaces']) for match in matches)
            counts['coincidentPlacedFacesRetained'] += sum(len(match['retainedNativeFaces']) for match in matches)
        if coincident_only and not (matches or missing):
            continue
        details[section] = detail
        counts['removedFaces'] += removed
        counts['unmatchedFaces'] += missing
        if not removed:
            continue
        if not rows:
            raise ValueError(f'{section}: removing alternate LODs would empty a scene page')
        path = scratch / f'{section}.w2p'
        boxes = np.array([bounds(faces['p']) for *_, faces in rows])
        packed = write_page(rows, boxes, bank, path, repacker, section=section)
        before_shadows, after_shadows = shadow_faces(original), shadow_faces(packed)
        if after_shadows - before_shadows or (before_shadows - after_shadows) - removed_shadows:
            raise ValueError(f'{section}: unchanged scenery lost or gained shadows')
        meta = dict(asset['metadata'], bounds=np.r_[boxes[:, :3].min(0), boxes[:, 3:].max(0)].tolist(),
                    sourceMeshCount=len(rows), sourceIndexCount=sum(row[4].size for row in rows),
                    sourceVertexCount=sum(row[4].size for row in rows))
        changes[identity] = path, meta
        if len(changes) % 100 == 0:
            print(f'{len(changes)} placement pages corrected', flush=True)
    with closing(Writer(destination, symbols['sourceManifest'], symbols['compilerFingerprint'],
                        symbols['worldDefinition'])) as writer:
        for identity, asset in sorted(city.assets.items(), key=lambda pair: pair[1]['first']):
            if identity in changes:
                path, metadata = changes[identity]
                payload = path.read_bytes()
            else:
                payload, metadata = city.read_id(identity), None
            if copy_asset(writer, city, identity, asset, payload, metadata) != identity.hex():
                raise ValueError(f'Asset identity changed for {asset_key(asset)}')
        built = writer.finish()
    with closing(Reader(destination)) as after:
        if after.build.hex() != built['buildId'] or after.assets.keys() != city.assets.keys():
            raise ValueError('Destination build readback differs')
        for identity, asset in city.assets.items():
            result = after.assets[identity]
            if identity in changes:
                path, metadata = changes[identity]
                if result['metadata'] != metadata or after.read_id(identity) != path.read_bytes():
                    raise ValueError(f'Changed page readback differs for {asset_key(asset)}')
            elif result['metadata'] != asset['metadata'] or result['sha'] != asset['sha']:
                raise ValueError(f'Unchanged asset differs for {asset_key(asset)}')
    return built, dict(counts, changedPages=len(changes)), details


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('mount', 'native_extraction', 'source_ir', 'source_inventory', 'output'):
        parser.add_argument(key, type=Path)
    parser.add_argument('--repacker', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--coincident-only', action='store_true',
                        help='Match remaining coincident LODs after an earlier placement repair')
    args = parser.parse_args()
    args.output = args.output.resolve()
    if args.output.exists() or args.report.exists():
        raise FileExistsError('Provide a new mount and report destination')
    ledger_path = args.native_extraction / 'world.json'
    ledger = json_file(ledger_path)
    manifest = json_file(args.source_inventory)
    imported = json_file(args.source_ir / 'import-summary.json')
    if (ledger.get('sourceGame') != 'undercover' or ledger.get('format') != 'zl-world-mesh@1'
            or imported['decodeErrors'] or imported['mode'] != 'world'
            or imported['inventorySha256'] != digest(args.source_inventory)
            or any(manifest['files'][f'TRACKS/{name}']['sha256'] != hashed.lower()
                   for name, hashed in ledger['sourceHashes'].items())):
        raise ValueError('The native extraction and scene IR must be from the same Undercover original')
    lod_only = scenery_lods(args.source_ir)
    sources = {row['id'] + SOURCE_SECTION_OFFSET: args.native_extraction / row['file'] for row in ledger['pages']}
    install, generation = mounted_location(args.mount)
    source_city = generation / 'Components/TriCityBay'
    original_mount = json_file(source_city / 'mount.json')
    if (digest(source_city / 'mount.json') != install['components']['TriCityBay']
            or digest(source_city / 'World/L5RA.w2i') != original_mount['indexSha256']):
        raise ValueError('Source mount manifest differs from its data')
    with TemporaryDirectory(prefix='.uc-placement-', dir=args.output.parent) as folder:
        scratch = Path(folder)
        stage = scratch / 'mount'
        target_generation = stage / 'W2CMWPublic/generations' / install['generation']
        component = target_generation / 'Components/TriCityBay'
        with closing(Reader(source_city / 'World')) as city, closing(Reader(generation / 'World')) as base:
            city_definition = json.loads(city.read(1, 'world-definition'))
            if (city_definition['nativeExtractor']['sha256'] != digest(ledger_path)
                    or city.build.hex() != original_mount['buildId']):
                raise ValueError('Mount does not come from the supplied native extraction')
            built, counts, pages = rebuild(city, base, sources, lod_only, component / 'World', scratch,
                                           args.repacker.resolve(), args.coincident_only)
        shutil.copytree(args.mount / 'TRACKS', stage / 'TRACKS', copy_function=os.link)
        shutil.copytree(generation / 'World', target_generation / 'World', copy_function=os.link)
        os.link(source_city / 'collision.wmc', component / 'collision.wmc')
        mount = dict(original_mount, buildId=built['buildId'], indexSha256=digest(component / 'World/L5RA.w2i'))
        (component / 'mount.json').write_bytes(canonical(mount))
        install['components']['TriCityBay'] = digest(component / 'mount.json')
        (stage / 'W2CMWPublic/installation.json').write_bytes(canonical(install))
        report = dict(sourceBuild=original_mount['buildId'], buildId=built['buildId'], counts=counts, pages=pages,
                      unchangedCollision=digest(component / 'collision.wmc'))
        # A scanner can briefly hold recently written files on Windows.
        for attempt in range(5):
            try:
                stage.rename(args.output)
                break
            except PermissionError:
                if attempt == 4:
                    shutil.copytree(stage, args.output, copy_function=os.link)
                    break
                time.sleep(0.4)
        args.report.write_bytes(canonical(report))
        print(counts, flush=True)


if __name__ == '__main__':
    main()
