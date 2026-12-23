"""Apply source-derived Undercover material bakes to a mounted Tri-City Bay."""

import argparse
from collections import Counter, defaultdict
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, closing
import json
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import zlib

import numpy as np

from compile_assembly import to_dds
from undercover_mw_junction import (
    AUTHORED_SCENERY, LANDING_CONCRETE_BARRIER, LANDING_RAIL_SECTION, NATIVE_SCENERY,
    asset_key, bounds, copy_asset, digest, face_keys, json_file, make_bank, material_rows, mounted_location,
)


def checked_bakes(city, manifest_path, extraction):
    manifest = json_file(manifest_path)
    declared = {}
    for entry in manifest['materials']:
        source = entry['texture']
        path = (manifest_path.parent / entry['file']).resolve()
        if source in declared or path.parent != manifest_path.parent.resolve():
            raise ValueError('Duplicate or invalid baked texture entry')
        usage, blend = entry['usage'], entry['blend']
        if usage not in (0, 1, 2) or blend not in (0, 1, 2):
            raise ValueError('Invalid baked material render state')
        data = path.read_bytes()
        if digest(path) != entry['sha256']:
            raise ValueError('Baked texture does not match its manifest')
        baked, _ = to_dds(data)
        declared[source] = entry, baked

    baked_assets = {}
    states = {}
    covered = set()
    for identity, asset in city.assets.items():
        meta = asset['metadata']
        native = meta.get('nativeTextureHash')
        if asset['kind'] != 32 or meta.get('variant') or not native:
            continue
        native = int(native, 16)
        if native not in declared:
            continue
        entry, baked = declared[native]
        alias = int(meta['sourceTextureHash'], 16)
        recorded = meta.get('source', {}).get('texture', {}).get('Name')
        if not entry.get('name') or recorded not in (entry['name'], f'SFX_TRACKBARRIER_{entry["name"]}'):
            raise ValueError(f'Baked texture name disagrees with mounted source {native:08x}')
        height, width = struct.unpack_from('<2I', baked, 12)
        existing = city.read_id(identity)
        raw = extraction / 'textures' / f'{native}.texture'
        if digest(raw) != entry['colorSha256'] or to_dds(raw.read_bytes())[0] != existing:
            raise ValueError(f'Baked texture source differs from the mounted diffuse: {recorded}')
        original_h, original_w = struct.unpack_from('<2I', existing, 12)
        if min(height - original_h, width - original_w) < 0 or height * original_w != width * original_h:
            raise ValueError(f'Baked texture would change normalized atlas sampling for {recorded}')
        baked_assets[identity] = (baked, {**meta, 'sourceTextureBake':{
            'kind':entry['kind'], 'mask':entry.get('mask'), 'previousSha256':asset['sha'].hex(),
        }})
        states[alias] = entry
        covered.add(native)
    if covered != declared.keys():
        raise ValueError(f'Baked source hashes absent from the mounted component: {set(declared) - covered}')
    return baked_assets, states


def create_bank(original, states, extra=()):
    rows, tail = material_rows(original)
    for alias, entry in states.items():
        row = bytearray(rows[alias])
        struct.pack_into('<2I', row, 4, entry['usage'], entry['blend'])
        if 'tile' in entry:
            struct.pack_into('<I', row, 16, entry['tile'])
        rows[alias] = row
    for assets in extra:
        for key, (_, _, state) in assets.items():
            if key in rows:
                raise ValueError(f'Undercover material alias collision {key:08x}')
            rows[key] = struct.pack('<5I8iI4f4i',key,*state,*([0] * 9),1,1,1,0,*([0] * 4))
    return make_bank(original, rows, tail)


def patch_draws(page, states, counters):
    if page[:8] != b'W2GPAGE2':
        raise ValueError('Expected W2GPAGE2')
    count = struct.unpack_from('<I', page, 32)[0]
    draws = struct.unpack_from('<Q', page, 64)[0]
    spans = struct.unpack_from('<I', page, 40)[0]
    span_at = struct.unpack_from('<Q', page, 72)[0]
    opaque_at, alpha_at = struct.unpack_from('<2Q', page, 88)
    payload = struct.unpack_from('<Q', page, 208)[0]
    if zlib.crc32(page[256:payload]) != struct.unpack_from('<I', page, 204)[0]:
        raise ValueError('Packed draw table failed its checksum')
    result = bytearray(page)
    old_groups, new_groups = [], []
    split = [[], []]
    edited = False
    for i in range(count):
        at = draws + i * 128
        _, material = struct.unpack_from('<2I', page, at)
        old_pass, = struct.unpack_from('<I', page, at + 116)
        new_pass = int(bool(states[material]['blend'])) if material in states else old_pass
        if new_pass != old_pass:
            edited = True
            struct.pack_into('<I', result, at + 116, new_pass)
            counters['blendDrawsReclassified'] += 1
        split[new_pass].append(i)
        old_groups.append((material, old_pass))
        new_groups.append((material, new_pass))
    if not edited:
        return page

    # Render groups are identified by (material, pass) within a cluster.
    # Check the substitution preserves both partition and first-draw order.
    groups = defaultdict(list)
    for i in range(spans):
        draw, cluster = struct.unpack_from('<2I', page, span_at + i * 32)
        groups[cluster].append(draw)
    for members in groups.values():
        old, new = defaultdict(list), defaultdict(list)
        for i in members:
            old[old_groups[i]].append(i)
            new[new_groups[i]].append(i)
        if list(old.values()) != list(new.values()):
            raise ValueError('Material repair would change a saved render-group identity')

    if alpha_at != opaque_at + struct.unpack_from('<I', page, 48)[0] * 4:
        raise ValueError('Packed draw pass table is malformed')
    struct.pack_into('<2I', result, 48, len(split[0]), len(split[1]))
    struct.pack_into('<Q', result, 96, opaque_at + 4 * len(split[0]))
    struct.pack_into(f'<{count}I', result, opaque_at, *split[0], *split[1])
    struct.pack_into('<2I', result, 200, 0, zlib.crc32(result[256:payload]))
    struct.pack_into('<I', result, 200, zlib.crc32(result[:256]))
    if result[payload:] != page[payload:]:
        raise ValueError('Material repair changed the original geometry payload')
    return bytes(result)


def matching_concrete(existing, donor):
    from rc7_bridge_scenery import draw_rows
    original = [r for r in draw_rows(donor) if r[0] == LANDING_CONCRETE_BARRIER and r[1] == AUTHORED_SCENERY]
    targets = [i for i, row in enumerate(existing) if row[0] == LANDING_CONCRETE_BARRIER and row[1] == AUTHORED_SCENERY]
    if len(targets) != 1 or len(original) != 1:
        raise ValueError('Original concrete barrier run is ambiguous')
    target = targets[0]
    have = {k.tobytes() for k in face_keys(existing[target][4])}
    before = {k.tobytes() for k in face_keys(original[0][4])}
    if not have & before:
        raise ValueError('Retained concrete barrier does not match the original run')
    existing[target] = original[0]


def repack_page(rows, section, bank, temp, repacker):
    from rc7_bridge_scenery import write_page
    extents = np.asarray([bounds(row[4]['p']) for row in rows])
    new_page = write_page(rows, extents, bank, temp / f'{section}.w2p', repacker, section=section)
    return new_page, {
        'bounds': np.r_[extents[:, :3].min(0), extents[:, 3:].max(0)].tolist(),
        'sourceMeshCount': len(rows),
        'sourceIndexCount': sum(row[4].size for row in rows),
        'sourceVertexCount': sum(row[4].size for row in rows),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('source', 'native', 'bakes', 'output', 'engine', 'report'):
        parser.add_argument(f'--{name}', type=Path, required=True)
    parser.add_argument('--concrete-donor', type=Path)
    parser.add_argument('--repacker', type=Path)
    parser.add_argument('--sidecar', type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.engine.resolve()))
    from bundle import Reader, Writer, canonical

    install, generation = mounted_location(args.source)
    branch = args.output / 'W2CMWPublic/generations' / install['generation']
    original_city = generation / 'Components/TriCityBay'
    updated_city = branch / 'Components/TriCityBay'
    counters = Counter()
    edited_sections = []
    with ExitStack() as stack:
        city = stack.enter_context(closing(Reader(original_city / 'World')))
        replacements, states = checked_bakes(city, args.bakes, args.native)
        original_bank = city.read(11, 'effective-materials')
        extras = []
        surface = road = None
        if args.sidecar:
            from undercover_layer_bakes import LayerBakes
            from undercover_surface_bakes import SurfaceBakes
            aliases = {int(a['metadata']['nativeTextureHash'],16): int(a['metadata']['sourceTextureHash'],16)
                       for a in city.assets.values() if a['kind'] == 32 and 'nativeTextureHash' in a['metadata']
                       and not a['metadata'].get('nativeLayer') and not a['metadata'].get('variant')}
            occupied = set(material_rows(original_bank)[0])
            road = LayerBakes(args.sidecar, args.native, args.bakes, aliases, occupied)
            surface = SurfaceBakes(args.sidecar, args.native, aliases, road.occupied)
            extras.extend((surface.assets, road.assets))
        if args.concrete_donor:
            _, donor = mounted_location(args.concrete_donor)
            donor = stack.enter_context(closing(Reader(donor / 'Components/TriCityBay/World')))
        definition = json.loads(city.read(1, 'world-definition'))
        provenance = {'undercoverBakes':digest(args.bakes), 'previousCity':city.build.hex(),
                      'bakedMaterials':len(states)}
        if args.sidecar:
            provenance['sidecarSha256'] = digest(args.sidecar)
        definition['undercoverMaterialBakes'] = provenance
        args.output.mkdir(exist_ok=False)
        with tempfile.TemporaryDirectory(prefix='zl-uc-textures-') as folder, ThreadPoolExecutor(max_workers=4) as pool:
            from rc7_bridge_scenery import draw_rows
            writer = stack.enter_context(closing(Writer(updated_city / 'World', provenance,
                                                       city.headers[1][160:192].hex(), definition)))
            writer.add(1, 'world-definition', canonical(definition), role=3)
            pending = deque()

            def write_pending():
                meta, asset, future = pending.popleft()
                page, fields = future.result()
                writer.add(21, asset_key(asset), page, {**meta, **fields}, count=asset['count'], stride=asset['stride'],
                           dependencies=[(3,11,'effective-materials')])

            for identity, asset in city.assets.items():
                meta = asset['metadata']
                if asset['kind'] in (1, 11) and asset_key(asset) in ('world-definition', 'effective-materials'):
                    continue
                if identity in replacements:
                    payload, rebaked = replacements[identity]
                    writer.add(32, asset_key(asset), payload, rebaked, count=asset['count'], stride=asset['stride'])
                    continue
                if asset['kind'] != 21 or 'ucSourceSection' not in meta:
                    copy_asset(writer, city, identity, asset)
                    continue
                section = meta['sourceSection']
                native_section = meta['ucSourceSection']
                page = city.read_id(identity)
                counters['convertedSectionsAudited'] += 1
                concrete = args.concrete_donor and section == LANDING_RAIL_SECTION
                surfaces = surface and native_section in surface.plans
                roads = road and native_section in road.source_sections
                if concrete or surfaces or roads:
                    after_state = patch_draws(page, states, counters)
                    rows = list(draw_rows(after_state))
                    baseline = rows.copy()
                    if roads:
                        rows = road.apply(native_section, rows)
                    if surfaces:
                        rows = surface.apply(native_section, rows)
                    if concrete:
                        matching_concrete(rows, donor.read(21, f'section/{section}'))
                    if len(rows) != len(baseline) or any(a[:4] != b[:4] or a[4].tobytes() != b[4].tobytes()
                                                        for a, b in zip(rows, baseline)):
                        edited_sections.append(section)
                        pending.append((meta, asset, pool.submit(repack_page, rows, section,
                            create_bank(original_bank, states, extras), Path(folder), args.repacker)))
                        counters['sectionsRepacked'] += 1
                        if len(pending) >= 6:
                            write_pending()
                        if counters['sectionsRepacked'] % 100 == 0:
                            print(f"repacked {counters['sectionsRepacked']} Undercover sections", flush=True)
                        continue
                    updated = after_state
                else:
                    updated = patch_draws(page, states, counters)
                if updated != page:
                    edited_sections.append(section)
                writer.add(21, asset_key(asset), updated, meta, count=asset['count'], stride=asset['stride'],
                           dependencies=[(3,11,'effective-materials')])

            while pending:
                write_pending()
            writer.add(11, 'effective-materials', create_bank(original_bank, states, extras), role=3)
            for assets in extras:
                for key, (data, metadata, _) in assets.items():
                    writer.add(32, f'texture/{key:08x}', to_dds(data)[0], metadata)
            built = writer.finish()

    shutil.copytree(generation / 'World', branch / 'World', copy_function=os.link)
    shutil.copytree(args.source / 'TRACKS', args.output / 'TRACKS', copy_function=os.link)
    os.link(original_city / 'collision.wmc', updated_city / 'collision.wmc')
    mount = json_file(original_city / 'mount.json')
    mount.update(buildId=built['buildId'], indexSha256=digest(updated_city / 'World/L5RA.w2i'))
    (updated_city / 'mount.json').write_bytes(canonical(mount))
    install['components']['TriCityBay'] = digest(updated_city / 'mount.json')
    (args.output / 'W2CMWPublic/installation.json').write_bytes(canonical(install))
    report = {**provenance, **counters, 'buildId':built['buildId'], 'editedSections':sorted(edited_sections),
              'surfaceBake':dict(surface.counts) if surface else {}, 'layerBake':dict(road.counts) if road else {},
              'restoredConcrete':args.concrete_donor is not None}
    args.report.write_bytes(canonical(report))
    print(json.dumps(report, ensure_ascii=False))


if __name__ == '__main__':
    main()
