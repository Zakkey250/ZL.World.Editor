"""Bake verified non-affine Undercover terrain UV charts on an existing mount."""

import argparse
from collections import Counter, defaultdict, deque
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, closing
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile

import numpy as np

from apply_undercover_texture_bakes import create_bank, repack_page
from compile_assembly import to_dds
from undercover_layer_bakes import _native_uv
from undercover_mw_junction import (
    asset_key, copy_asset, digest, json_file, material_rows, mounted_location,
)
from undercover_surface_bakes import SurfaceBakes, fit_terrain_uv
from undercover_terrain_uv import raster_terrain_uv


def geometry_key(face, uv):
    return (face['p'].tobytes(), uv.tobytes())


class TerrainCharts:
    def __init__(self, surfaces):
        self.surfaces = surfaces
        self.plans = {}
        self.charts = {}
        self.counts = Counter()
        for section, batches in surfaces.plans.items():
            found = {}
            for batch, runs in batches.items():
                candidates = []
                for run, binding in runs:
                    if not binding or binding['kind'] != 'terrain':
                        continue
                    key = binding['model'], binding['index']
                    if key not in self.charts:
                        index = binding['uvOffset'] // 84
                        values = surfaces.uv[index:index + binding['faces'], :, 3:7]
                        self.charts[key] = fit_terrain_uv(values) is None
                    if self.charts[key]:
                        candidates.append((run, binding))
                if candidates:
                    found[batch] = candidates
            if found:
                self.plans[section] = found
        self.charts.clear()

    def chart(self, binding, uv):
        slots = binding['slots']
        identity = ('terrain-chart', slots[0], slots[1], slots[3], binding['model'], binding['index'])
        if identity not in self.charts:
            surfaces = self.surfaces
            try:
                mask = surfaces.image(slots[0], 'L')
                width = max(128, min(512, mask.shape[1] * 4))
                height = max(128, min(512, mask.shape[0] * 4))
                exact = raster_terrain_uv(uv, width, height)
                if exact is None:
                    self.charts[identity] = None
                else:
                    mesh_uv, domain, detail_uv = exact
                    data = surfaces.composite_terrain(slots, width, height, domain, detail_uv)
                    texture = surfaces.register(identity, binding['names'][1], slots[1], (0,0,3,0), data)
                    self.charts[identity] = (texture, mesh_uv)
            except FileNotFoundError:
                self.charts[identity] = None
                self.counts['missingTerrainSource'] += 1
        return self.charts[identity]

    def apply(self, section, original, current):
        selected = self.plans[section]
        aliases = self.surfaces.aliases
        removed = defaultdict(set)
        additions = []
        allowed = {aliases.get(key) for _, key in selected}
        for runs in selected.values():
            allowed.update(aliases.get(binding['slots'][1]) for _, binding in runs)
        lookup = defaultdict(list)
        for slot, row in enumerate(current):
            if row[0] not in allowed:
                continue
            for i, f in enumerate(row[4]):
                lookup[geometry_key(f, f['uv'])].append((slot, i))

        for (layer, source), uv in _native_uv(self.surfaces.pages[section], selected):
            alias = aliases.get(source)
            matches = [row for row in original if row[0] == alias and len(row[4]) == len(uv)
                       and np.array_equal(row[4]['uv'], uv)]
            if len(matches) != 1:
                self.counts['sourceBatchKept'] += 1
                continue
            for run, binding in selected[layer, source]:
                start, count = run['FirstFace'], run['Faces']
                piece = matches[0][4][start:start+count]
                index = binding['uvOffset'] // 84
                raw_uv = self.surfaces.uv[index:index+count, :, 3:7]
                if run['Instance'] in self.surfaces.mirrors:
                    raise ValueError('Unexpected mirrored terrain chart')
                channel = binding['nativeUv']
                if not np.array_equal(raw_uv[..., channel*2:channel*2+2], piece['uv']):
                    self.counts['sourceRunKept'] += 1
                    continue
                base = aliases.get(binding['slots'][1])
                final_uv = raw_uv[..., 2:] if base else piece['uv']
                found = []
                for face, face_uv in zip(piece, final_uv, strict=True):
                    candidates = [pair for pair in lookup[geometry_key(face, face_uv)]
                                  if current[pair[0]][0] == (base or alias) and pair[1] not in removed[pair[0]]]
                    if len(candidates) != 1:
                        break
                    found.append(candidates[0])
                if len(found) != len(piece) or len(found) != len(set(found)):
                    self.counts['unmatchedChartRunsKept'] += 1
                    continue
                chart = self.chart(binding, raw_uv)
                if chart is None:
                    self.counts['conflictingChartRunsKept'] += 1
                    continue
                texture, atlas_uv = chart
                surfaces = np.asarray([current[slot][4][i] for slot, i in found], dtype=piece.dtype)
                surfaces['uv'] = atlas_uv.astype('<f4')
                row = current[found[0][0]]
                additions.append((texture, row[1], 0, row[3], surfaces))
                for slot, index in found:
                    removed[slot].add(index)
                self.counts['addedChartRuns'] += 1
                self.counts['addedChartFaces'] += len(piece)
        if not additions:
            return current
        keep = []
        for slot, row in enumerate(current):
            faces = row[4]
            if removed[slot]:
                mask = np.ones(len(faces), dtype=np.bool_)
                mask[list(removed[slot])] = False
                faces = faces[mask]
            if len(faces):
                keep.append((*row[:4], faces))
        return keep + additions


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('source','original','native','sidecar','output','engine','repacker','report'):
        parser.add_argument(f'--{name}', type=Path, required=True)
    args = parser.parse_args()
    sys.path.insert(0, str(args.engine.resolve()))
    from bundle import Reader, Writer, canonical
    from rc7_bridge_scenery import draw_rows

    install, generation = mounted_location(args.source)
    _, reference = mounted_location(args.original)
    city = generation / 'Components/TriCityBay'
    branch = args.output / 'W2CMWPublic/generations' / install['generation']
    destination = branch / 'Components/TriCityBay'
    with ExitStack() as stack:
        reader = stack.enter_context(closing(Reader(city/'World')))
        original = stack.enter_context(closing(Reader(reference/'Components/TriCityBay/World')))
        aliases = {int(a['metadata']['nativeTextureHash'],16): int(a['metadata']['sourceTextureHash'],16)
                   for a in original.assets.values() if a['kind']==32 and 'nativeTextureHash' in a['metadata']
                   and not a['metadata'].get('nativeLayer') and not a['metadata'].get('variant')}
        old_bank = reader.read(11, 'effective-materials')
        occupied = set(material_rows(old_bank)[0])
        surfaces = SurfaceBakes(args.sidecar, args.native, aliases, occupied)
        charts = TerrainCharts(surfaces)
        definition = json.loads(reader.read(1, 'world-definition'))
        provenance = {'previousCity':reader.build.hex(), 'terrainUvSidecar':digest(args.sidecar),
                      'candidateSections':len(charts.plans)}
        definition['undercoverTerrainChartBake'] = provenance
        args.output.mkdir(exist_ok=False)
        edited = []
        with tempfile.TemporaryDirectory(prefix='zl-uc-exact-terrain-') as folder, ThreadPoolExecutor(max_workers=4) as pool:
            writer = stack.enter_context(closing(Writer(destination/'World', provenance, reader.headers[1][160:192].hex(), definition)))
            writer.add(1, 'world-definition', canonical(definition), role=3)
            pending = deque()

            def write_pending():
                asset, future = pending.popleft()
                page, meta = future.result()
                writer.add(21, asset_key(asset), page, {**asset['metadata'], **meta}, count=asset['count'],
                           stride=asset['stride'], dependencies=[(3,11,'effective-materials')])

            for identity, asset in reader.assets.items():
                key = asset_key(asset)
                if (asset['kind'],key) in ((1,'world-definition'),(11,'effective-materials')):
                    continue
                meta = asset['metadata']
                if asset['kind'] == 21 and meta.get('ucSourceSection') in charts.plans:
                    old = list(draw_rows(original.read(asset['kind'],key)))
                    before = list(draw_rows(reader.read_id(identity)))
                    after = charts.apply(meta['ucSourceSection'], old, before)
                    if after is not before:
                        section = meta['sourceSection']
                        edited.append(section)
                        bank = create_bank(old_bank, {}, [surfaces.assets])
                        pending.append((asset,pool.submit(repack_page, after, section, bank, Path(folder),args.repacker)))
                        if len(pending) >= 6:
                            write_pending()
                        continue
                copy_asset(writer, reader, identity, asset)

            while pending:
                write_pending()
            writer.add(11, 'effective-materials', create_bank(old_bank, {}, [surfaces.assets]), role=3)
            for key, (data, meta, _) in surfaces.assets.items():
                writer.add(32, f'texture/{key:08x}', to_dds(data)[0], meta)
            built = writer.finish()

    shutil.copytree(generation/'World', branch/'World', copy_function=os.link)
    shutil.copytree(args.source/'TRACKS',args.output/'TRACKS', copy_function=os.link)
    os.link(city/'collision.wmc',destination/'collision.wmc')
    mount = json_file(city/'mount.json')
    mount.update(buildId=built['buildId'], indexSha256=digest(destination/'World/L5RA.w2i'))
    (destination/'mount.json').write_bytes(canonical(mount))
    install['components']['TriCityBay'] = digest(destination/'mount.json')
    (args.output/'W2CMWPublic/installation.json').write_bytes(canonical(install))
    report = {**provenance, **charts.counts, 'textures':len(surfaces.assets), 'editedSections':sorted(edited),
              'buildId':built['buildId']}
    args.report.write_bytes(canonical(report))
    print(json_file(args.report))


if __name__ == '__main__':
    main()
