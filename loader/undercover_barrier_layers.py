"""Preserve Undercover barrier layers in an MW mount using native model ranges.

Run after packing and texture baking, using the same native extraction as the
mount. The destination is a separate mount so editor projects can migrate their
saved draw keys before adopting it.
"""

import argparse
from collections import Counter, defaultdict
from contextlib import closing
import hashlib
from itertools import permutations
import os
from pathlib import Path
import shutil
import struct
from tempfile import TemporaryDirectory
import zlib

import lz4.block
import numpy as np

from bundle import Reader, Writer, canonical
from rc7_bridge_scenery import VERTEX, draw_rows, write_page
from tri_city_bay import place_points
from undercover_layer_rules import barrier_mask, barrier_ranges, race_barrier
from undercover_mw_junction import (
    AUTHORED_SCENERY, SOURCE_SECTION_OFFSET,
    asset_key, bounds, digest, face_keys, json_file, make_bank, material_rows,
    mesh_batches, mounted_location, role, textures,
)


def raw_texture(meta):
    for recipe in ('ucLayerBake', 'ucSurfaceBake'):
        if recipe in meta:
            return meta[recipe]['source']
    value = meta.get('nativeTextureHash', meta.get('ucTexture'))
    return int(value.split('/', 1)[0], 16) if value else None


def texture_name(meta):
    return meta.get('source', {}).get('texture', {}).get('Name', '')


def typed(meta):
    name = texture_name(meta).lower()
    return name.startswith('sfx_trackbarrier') or 'racewall' in name


def keys(faces):
    return [row.tobytes() for row in face_keys(faces)]


def sequence_key(triangles):
    return hashlib.sha256(b''.join(triangles)).digest()


def native_faces(mesh, placement, ranges, skip_layers=(8, 10)):
    positive = defaultdict(set)
    negative = defaultdict(set)
    whole_walls = defaultdict(set)
    whole_other = defaultdict(set)
    position_runs = defaultdict(lambda: ([], []))
    source_counts = Counter()
    hashes = {texture for _, texture in ranges}
    for layer, raw, points, indices in mesh_batches(mesh):
        if raw not in hashes or not len(indices) or layer in skip_layers:
            continue
        eligible = barrier_mask(ranges, layer, raw, len(indices))
        xyz = points[:, :3] if placement is None else place_points(
            points[:, [0, 2, 1]] * [1, -1, 1], placement).astype('<f4')
        faces = np.empty(indices.shape, dtype=VERTEX)
        faces['p'] = xyz[indices]
        source_counts[raw] += int(eligible.sum())
        if placement is None:
            wall_runs, other_runs = position_runs[raw]
            wall_runs.append(faces['p'][eligible])
            other_runs.append(faces['p'][~eligible])
            continue
        wall_keys = keys(faces[eligible])
        other_keys = keys(faces[~eligible])
        positive[raw].update(wall_keys)
        negative[raw].update(other_keys)
        if not other_keys:
            whole_walls[raw].add(sequence_key(wall_keys))
        if not wall_keys:
            whole_other[raw].add(sequence_key(other_keys))
    return positive, negative, source_counts, whole_walls, whole_other, position_runs


def nearby_faces(source, queries, tolerance=0.0015):
    """Account for floating point roundoff in the independent legacy converter."""
    matched = np.zeros(len(queries), dtype=bool)
    if not len(source):
        return matched
    centers = source.mean(1)
    query_centers = queries.mean(1)
    axis = np.ptp(centers, axis=0).argmax()
    order = np.argsort(centers[:, axis])
    values = centers[order, axis]
    corners = list(permutations(range(3)))
    for first in range(0, len(queries), 256):
        last = first + 256
        local = query_centers[first:last]
        lo = np.searchsorted(values, local[:, axis] - tolerance * 1.5)
        hi = np.searchsorted(values, local[:, axis] + tolerance * 1.5, side='right')
        sizes = hi - lo
        right = np.cumsum(sizes)
        if not len(right) or not right[-1]:
            continue
        query_ids = np.repeat(np.arange(len(local)), sizes)
        source_ids = order[np.arange(right[-1]) + np.repeat(lo + sizes - right, sizes)]
        close = np.abs(local[query_ids] - centers[source_ids]).max(1) <= tolerance * 1.5
        if not close.any():
            continue
        q = query_ids[close] + first
        a, b = queries[q], source[source_ids[close]]
        aligned = np.abs(a[:, :, None] - b[:, None, :]).max(3) <= tolerance
        same = np.logical_or.reduce([aligned[:, range(3), inds].all(1) for inds in corners])
        matched[q[same]] = True
    return matched


def draw_table(page):
    size, = struct.unpack_from('<I', page, 32)
    start, = struct.unpack_from('<Q', page, 64)
    return [struct.unpack_from('<I104xI', page, start + i * 128 + 4) for i in range(size)]


def patch_materials(page, replacements):
    result = bytearray(page)
    draw, = struct.unpack_from('<Q', page, 64)
    payload, = struct.unpack_from('<Q', page, 208)
    if zlib.crc32(page[256:payload]) != struct.unpack_from('<I', page, 204)[0]:
        raise ValueError('Packed draw table failed its checksum')
    for slot, alias in replacements.items():
        struct.pack_into('<I', result, draw + 128 * slot + 4, alias)
    struct.pack_into('<2I', result, 200, 0, zlib.crc32(result[256:payload]))
    struct.pack_into('<I', result, 200, zlib.crc32(result[:256]))
    if result[payload:] != page[payload:]:
        raise ValueError('A material-only edit touched the geometry payload')
    return bytes(result)


def shadow_faces(page):
    """Compare shadow triangles independently of repacker cluster boundaries."""
    count, = struct.unpack_from('<I', page, 44)
    clusters, _, _, table = struct.unpack_from('<4Q', page, 56)
    decoded = {}
    faces = Counter()
    for slot in range(count):
        owner, cluster, _, indices, start = struct.unpack_from('<5I', page, table + slot * 32)
        if cluster not in decoded:
            offset, size, raw_size, vertices, main, shadow, codec = struct.unpack_from(
                '<3Q4I', page, clusters + cluster * 128)
            payload = page[offset:offset + size]
            raw = lz4.block.decompress(payload, uncompressed_size=raw_size) if codec == 1 else payload
            points = np.frombuffer(raw, VERTEX, vertices)['p']
            refs = np.frombuffer(raw, '<u2', shadow, vertices * VERTEX.itemsize + main * 2)
            decoded[cluster] = points, refs
        points, refs = decoded[cluster]
        selected = points[refs[start:start + indices]].reshape(-1, 9)
        faces.update((owner, tri.tobytes()) for tri in selected)
    return faces


def barrier_alias(original, assets, states, aliases):
    if original in aliases:
        return aliases[original][0]
    ordinal = 0
    while True:
        seed = b'zl-undercover/native-barrier-draw\0' + struct.pack('<II', original, ordinal)
        alias, = struct.unpack_from('<I', hashlib.sha256(seed).digest())
        if alias and alias not in assets and alias not in states:
            break
        ordinal += 1
    reader, identity, asset = assets[original]
    meta = asset['metadata']
    original_name = texture_name(meta) or f'{original:08x}'
    source = meta.get('source', {})
    appearance = dict(source.get('texture', {}), Name=f'SFX_TRACKBARRIER_{original_name}',
                      OriginalName=original_name)
    metadata = dict(meta, sourceKey=f'texture/{alias:08x}', sourceTextureHash=f'{alias:08x}',
                    source=dict(source, texture=appearance), nativeLayer='barrierWalls',
                    barrierSourceAlias=f'{original:08x}', raceBarrier=True)
    states[alias] = struct.pack('<I', alias) + states[original][4:]
    aliases[original] = (alias, reader, identity, asset, metadata)
    return alias


def reclassify(page, mesh, placement, assets, states, aliases, report):
    ranges = barrier_ranges(mesh)
    if not ranges:
        return None
    material_hashes = {raw for _, raw in ranges}
    candidates = {}
    for draw, (material, owner) in enumerate(draw_table(page)):
        if owner == AUTHORED_SCENERY or material not in assets:
            continue
        meta = assets[material][2]['metadata']
        raw = raw_texture(meta)
        if raw in material_hashes:
            candidates[draw] = (raw, typed(meta))
    positive, negative, source_counts, whole_walls, whole_other, position_runs = native_faces(mesh, placement, ranges)
    report['sourceFaces'] = sum(source_counts.values())
    if not candidates:
        report['unmatchedNativeFaces'] = report['sourceFaces']
        return None
    rows = list(draw_rows(page))
    legacy_masks = {}
    if position_runs:
        by_raw = defaultdict(list)
        for slot, (raw, _) in candidates.items():
            by_raw[raw].append(slot)
        for raw, slots in by_raw.items():
            if raw not in position_runs:
                continue
            combined = np.concatenate([rows[slot][4]['p'] for slot in slots])
            pos, neg = (np.concatenate(items) for items in position_runs[raw])
            wall = nearby_faces(pos, combined)
            other = nearby_faces(neg, combined)
            ends = np.cumsum([len(rows[slot][4]) for slot in slots])[:-1]
            for slot, wanted, overlap in zip(slots, np.split(wall & ~other, ends), np.split(wall & other, ends), strict=True):
                legacy_masks[slot] = wanted
                report['ambiguousFaces'] += int(overlap.sum())
    changes = {}
    found = Counter()
    for draw, (raw, was_typed) in candidates.items():
        material, owner, order, light, faces = rows[draw]
        if placement is None:
            if draw not in legacy_masks:
                continue
            matches = legacy_masks[draw]
        else:
            wall, other = positive[raw], negative[raw]
            if not wall:
                continue
            triangles = keys(faces)
            ambiguous = sum(key in wall and key in other for key in triangles) if other else 0
            # Distinct runs can contain coincident triangles. The original complete
            # draw sequence resolves them without reclassifying the other draw.
            signature = sequence_key(triangles) if ambiguous else None
            exact_wall = signature in whole_walls[raw]
            exact_other = signature in whole_other[raw]
            if exact_wall != exact_other:
                matches = np.full(len(faces), exact_wall, dtype=bool)
                report['coincidentFacesResolvedByRun'] += ambiguous
            else:
                matches = np.fromiter((key in wall and key not in other for key in triangles), bool, len(faces))
                report['ambiguousFaces'] += ambiguous
        count = int(matches.sum())
        found[raw] += count
        if was_typed:
            report['alreadyClassifiedFaces'] += count
            continue
        if not count:
            continue
        alias = barrier_alias(material, assets, states, aliases)
        changes[draw] = (alias, matches)
        report['reclassifiedFaces'] += count
        if count < len(faces):
            report['splitDraws'] += 1
    report['unmatchedNativeFaces'] = sum(max(0, count - found[raw]) for raw, count in source_counts.items())
    if not changes:
        return None
    if all(mask.all() for _, mask in changes.values()):
        return patch_materials(page, {draw: alias for draw, (alias, _) in changes.items()})
    repaired_rows = []
    for draw, (material, owner, order, light, faces) in enumerate(rows):
        if draw not in changes:
            repaired_rows.append(rows[draw])
            continue
        alias, mask = changes[draw]
        if not mask.all():
            repaired_rows.append((material, owner, order, light, faces[~mask]))
        repaired_rows.append((alias, owner, order, light, faces[mask]))
    if sum(len(row[4]) for row in repaired_rows) != sum(len(row[4]) for row in rows):
        raise ValueError(f'{mesh.name}: splitting wall and other draws lost faces')
    return repaired_rows


def copy_asset(writer, reader, identity, asset, payload, metadata=None):
    dependencies = [(ref, kind, asset_key(reader.assets[target])) for ref, kind, target in asset['deps']]
    return writer.add(asset['kind'], asset_key(asset) if metadata is None else metadata['sourceKey'],
                      payload, asset['metadata'] if metadata is None else metadata, count=asset['count'],
                      stride=asset['stride'], dependencies=dependencies, role=role(reader, asset))


def repair_layer_metadata(city, sources):
    """Repair legacy aliases without changing the material IDs or saved draw keys."""
    race, permanent, names = set(), set(), {}
    for source in sources:
        for run in json_file(source.with_suffix('.models.json')):
            raw = run['Texture']
            if run.get('TextureName'):
                names[raw] = run['TextureName']
            if race_barrier(run):
                race.add(raw)
            elif run['Layer'] == 'BarrierWalls':
                permanent.add(raw)
    replacements = {}
    for material, (_, asset) in textures(city).items():
        meta = asset['metadata']
        source = meta.get('source', {})
        texture = source.get('texture', {})
        original = texture.get('OriginalName')
        if (meta.get('nativeLayer') != 'barrierWalls' or not original or meta.get('raceBarrier')):
            continue
        raw = raw_texture(meta)
        if raw in race and raw in permanent:
            raise ValueError(f'{material:08x}: old alias requires per-face separation of race and permanent scenery')
        if raw in race:
            continue
        # Legacy variants stored only a source hash as the original name.
        # Recover the real source name when the extraction provides it.
        name = names.get(raw, original) if original == meta.get('barrierSourceAlias') else original
        appearance = dict(texture, Name=name)
        appearance.pop('OriginalName')
        repaired = dict(meta, source=dict(source, texture=appearance))
        repaired.pop('nativeLayer')
        replacements[material] = repaired
    return replacements


def build_component(city, base, extraction, destination, scratch, repacker, legacy_evidence=None):
    symbols = json_file(city.root / 'L5RA.symbols.json')
    native = json_file(extraction / 'world.json')
    sources = {row['id'] + SOURCE_SECTION_OFFSET: extraction / row['file'] for row in native['pages']}
    placement = symbols['worldDefinition']
    if native['format'] != 'zl-world-mesh@1' or native['sourceGame'] != 'undercover':
        raise ValueError('Expected a ZL Native Undercover extraction')
    expected_hashes = placement.get('undercoverJunction', {}).get('sourceHashes')
    if expected_hashes and native['sourceHashes'] != expected_hashes:
        raise ValueError('Undercover source hashes differ from the mounted city')
    legacy_sources = {}
    if legacy_evidence:
        legacy = json_file(legacy_evidence / 'world.json')
        if not legacy.get('packedCoordinates') or legacy['sourceHashes'] != native['sourceHashes']:
            raise ValueError('Legacy source evidence must use identical source files and packed coordinates')
        legacy_sources = {row['id'] + SOURCE_SECTION_OFFSET: legacy_evidence / row['file'] for row in legacy['pages']}
    repaired_metadata = repair_layer_metadata(city, (*sources.values(), *legacy_sources.values()))
    bank = city.read(11, 'effective-materials')
    states, tail = material_rows(bank)
    assets = {key: (reader, identity, asset) for reader in (base, city)
              for key, (identity, asset) in textures(reader).items()}
    aliases, pages, audit = {}, {}, {}
    totals = Counter()
    for identity, asset in city.assets.items():
        if asset['kind'] != 21:
            continue
        section = asset['metadata']['sourceSection']
        totals['scannedPages'] += 1
        page = city.read_id(identity)
        if repaired_metadata:
            start, = struct.unpack_from('<Q', page, 64)
            restored = sum(struct.unpack_from('<I', page, start + slot * 128 + 20)[0] // 3
                           for slot, (material, _) in enumerate(draw_table(page)) if material in repaired_metadata)
            if restored:
                totals['restoredPermanentFaces'] += restored
                totals['restoredPermanentPages'] += 1
        if section in sources:
            mesh, transform = sources[section], placement
        else:
            totals['legacyPages'] += 1
            if section not in legacy_sources:
                continue
            mesh, transform = legacy_sources[section], None
        detail = Counter()
        result = reclassify(page, mesh, transform, assets, states, aliases, detail)
        if detail:
            audit[section] = detail
            totals.update(detail)
        if result is None:
            continue
        path = scratch / f'{section}.w2p'
        if isinstance(result, bytes):
            path.write_bytes(result)
        else:
            packed = write_page(result, [bounds(row[4]['p']) for row in result], make_bank(bank, states, tail),
                                path, repacker, section=section)
            if shadow_faces(page) != shadow_faces(packed):
                raise ValueError(f'{section}: splitting wall draws changed shadow coverage')
        pages[identity] = path
        if section in legacy_sources:
            totals['updatedLegacyPages'] += 1
        if len(pages) % 100 == 0:
            print(f'{len(pages)} pages updated', flush=True)
    totals['updatedPages'] = len(pages)
    totals['sourceBarrierPages'] = len(audit)
    totals['restoredPermanentAliases'] = len(repaired_metadata)
    built_bank = make_bank(bank, states, tail)
    altered = set(pages)
    texture_metadata = {texture_id: repaired_metadata[key] for key, (texture_id, _) in textures(city).items()
                        if key in repaired_metadata}
    with closing(Writer(destination, symbols['sourceManifest'], symbols['compilerFingerprint'], placement)) as writer:
        for identity, asset in sorted(city.assets.items(), key=lambda item: item[1]['first']):
            if asset['kind'] == 11 and asset_key(asset) == 'effective-materials':
                data = built_bank
                if aliases:
                    altered.add(identity)
            else:
                data = pages[identity].read_bytes() if identity in pages else city.read_id(identity)
            if copy_asset(writer, city, identity, asset, data, texture_metadata.get(identity)) != identity.hex():
                raise ValueError('Unexpected source asset identity change')
        for _, reader, identity, asset, meta in aliases.values():
            copy_asset(writer, reader, identity, asset, reader.read_id(identity), meta)
        built = writer.finish()
    with closing(Reader(destination)) as after:
        if after.build.hex() != built['buildId']:
            raise ValueError('New city manifest does not match its packed data')
        for identity, asset in city.assets.items():
            result = after.assets[identity]
            if (any(result[k] != asset[k] for k in ('kind', 'count', 'stride', 'deps'))
                    or result['metadata'] != texture_metadata.get(identity, asset['metadata'])):
                raise ValueError('Existing asset metadata changed')
            if (result['sha'] != asset['sha']) != (identity in altered):
                raise ValueError('An unexpected asset changed')
        output_assets = textures(after)
        output_bank, remainder = material_rows(after.read(11, 'effective-materials'))
        if output_bank != states or remainder != tail:
            raise ValueError('Unexpected material bank alteration')
        totals['verifiedAliases'] = len(aliases)
        for original, (alias, reader, identity, _, _) in aliases.items():
            copy, asset = output_assets[alias]
            if (not typed(asset['metadata']) or output_bank[original][4:] != output_bank[alias][4:]
                    or after.read_id(copy) != reader.read_id(identity)):
                raise ValueError(f'{alias:08x}: layer copy altered the texture or its render state')
        for identity, path in pages.items():
            if after.read_id(identity) != path.read_bytes():
                raise ValueError(f'{path.name}: packed page does not match its verified result')
    return built, dict(totals), audit, {f'{key:08x}': f'{row[0]:08x}' for key, row in aliases.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mount', type=Path)
    parser.add_argument('extraction', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--repacker', type=Path, required=True)
    parser.add_argument('--legacy-evidence', type=Path)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists() or args.report.exists():
        raise FileExistsError('The output mount and report must be new')
    install, origin = mounted_location(args.mount)
    source = origin / 'Components/TriCityBay'
    mount = json_file(source / 'mount.json')
    if (digest(source / 'mount.json') != install['components']['TriCityBay']
            or mount['indexSha256'] != digest(source / 'World/L5RA.w2i')):
        raise ValueError('Source mount integrity check failed')
    with TemporaryDirectory(prefix='.uc-barriers-', dir=args.output.parent) as folder:
        scratch = Path(folder)
        stage = scratch / 'mount'
        generation = stage / 'W2CMWPublic/generations' / install['generation']
        target = generation / 'Components/TriCityBay'
        with closing(Reader(source / 'World')) as city, closing(Reader(origin / 'World')) as base:
            built, counts, pages, aliases = build_component(city, base, args.extraction, target / 'World', scratch,
                                                           args.repacker.resolve(), args.legacy_evidence)
        shutil.copytree(origin / 'World', generation / 'World', copy_function=os.link)
        shutil.copytree(args.mount / 'TRACKS', stage / 'TRACKS', copy_function=os.link)
        os.link(source / 'collision.wmc', target / 'collision.wmc')
        before_build = mount['buildId']
        mount.update(buildId=built['buildId'], indexSha256=digest(target / 'World/L5RA.w2i'))
        (target / 'mount.json').write_bytes(canonical(mount))
        install['components']['TriCityBay'] = digest(target / 'mount.json')
        (stage / 'W2CMWPublic/installation.json').write_bytes(canonical(install))
        report = dict(sourceBuild=before_build, buildId=built['buildId'], counts=counts, pages=pages, aliases=aliases,
                      unchangedCollision=digest(target / 'collision.wmc'))
        stage.rename(args.output)
        args.report.write_bytes(canonical(report))
        print(counts, flush=True)


if __name__ == '__main__':
    main()
