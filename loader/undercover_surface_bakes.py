"""Restore UV-aware Undercover matte and layered terrain surfaces."""

from collections import Counter, defaultdict
from functools import lru_cache
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image

from compile_assembly import to_dds
from undercover_layer_bakes import _native_uv


def load(path):
    return json.loads(path.read_bytes())


def sample(image, uv, repeat):
    """Bilinear sample in normalized source texture coordinates."""
    height, width = image.shape[:2]
    pos = uv * [width, height] - .5
    lower = np.floor(pos).astype(np.int32)
    fraction = (pos - lower).astype(np.float32)
    upper = lower + 1
    if repeat:
        lower %= [width, height]
        upper %= [width, height]
    else:
        lower = np.clip(lower, 0, [width - 1, height - 1])
        upper = np.clip(upper, 0, [width - 1, height - 1])
    x, y = fraction.T[..., None]
    lo_x, lo_y = lower.T
    hi_x, hi_y = upper.T
    a = image[lo_y, lo_x] * (1 - x) + image[lo_y, hi_x] * x
    b = image[hi_y, lo_x] * (1 - x) + image[hi_y, hi_x] * x
    return a * (1 - y) + b * y


def fit_terrain_uv(values):
    uv0 = values[..., :2].reshape(-1, 2)
    uv1 = values[..., 2:].reshape(-1, 2)
    if uv0.min() < -.06 or uv0.max() > 1.06:
        return None
    design = np.c_[uv0, np.ones(len(uv0))]
    fit, _, rank, _ = np.linalg.lstsq(design, uv1, rcond=None)
    if rank != 3:
        return None
    fit = np.rint(fit * 1024).astype(np.float64) / 1024
    if np.max(abs(design @ fit - uv1)) > .045:
        return None
    # UVs are quantized in the source. Bound interpolation error to the
    # equivalent of roughly one 1/1024 step of the largest detail scale.
    return fit


def opaque_dds_mips(image):
    mips = []
    surface = Image.fromarray(image, 'RGB')
    while True:
        output = BytesIO()
        surface.save(output, format='DDS', pixel_format='DXT1')
        mips.append(output.getvalue()[128:])
        if surface.size == (1, 1):
            break
        surface = surface.resize(tuple(max(1, n // 2) for n in surface.size), Image.Resampling.BOX)
    height, width = image.shape[:2]
    return struct.pack('<5I', width, height, 0x31545844, 0, len(mips)) + b''.join(mips)


class SurfaceBakes:
    def __init__(self, sidecar_path, extraction, aliases, occupied):
        doc = load(sidecar_path)
        source = load(extraction / 'world.json')
        if doc['schema'] != 1 or doc['sourceGame'] != 'undercover':
            raise ValueError('Expected a verified Undercover material sidecar')
        self.aliases, self.occupied = aliases, occupied
        self.uv = np.memmap(sidecar_path.parent / doc['uvFile'], mode='r', dtype='<f4').reshape(-1, 3, 7)
        self.root = sidecar_path.parent / 'textures'
        self.mirrors = set(load(sidecar_path.parent / 'mirrors.json'))
        self.pages = {p['id']: extraction / p['file'] for p in source['pages']}
        self.counts = Counter()
        self.assets = {}
        self._aliases = {}
        bindings = defaultdict(list)
        for row in doc['modelMaterials']:
            bindings[row['model'], row['texture'], row['faces']].append(row)
        self.plans = {}
        for section, mesh in self.pages.items():
            batches = defaultdict(list)
            counts = Counter()
            for run in load(mesh.with_suffix('.models.json')):
                key = (run['Model'], run['Texture'], run['Faces'])
                choices = bindings[key]
                if not choices:
                    continue
                instance = run['Instance'], key
                ordinal = counts[instance]
                counts[instance] += 1
                binding = choices[ordinal % len(choices)] if len(choices) > 1 else choices[0]
                pair = run['Layer'], run['Texture']
                batches[pair].append((run, binding if binding['kind'] in ('matte', 'shadow', 'terrain') else None))
            selected = {pair: rows for pair, rows in batches.items() if any(b for _, b in rows)}
            if selected:
                self.plans[section] = selected

    @lru_cache(maxsize=72)
    def image(self, source, mode):
        path = self.root / f'{source}.texture'
        return np.asarray(Image.open(BytesIO(to_dds(path.read_bytes())[0])).convert(mode), dtype=np.float32) / 255

    def register(self, identity, name, native, state, data):
        known = self._aliases.get(identity)
        if known is not None:
            return known
        seed = b'ZL/UC/surface/' + repr(identity).encode() + sha256(data).digest()
        for salt in range(65536):
            key = int.from_bytes(sha256(seed + struct.pack('<I', salt)).digest()[:4], 'little')
            if key not in self.occupied and key:
                break
        else:
            raise ValueError('Could not allocate a baked Undercover surface texture')
        self.occupied.add(key)
        self._aliases[identity] = key
        self.assets[key] = data, {
            'sourceTextureHash': f'{key:08x}', 'variant':False,
            'source': {'texture': {'Name': name}}, 'ucSurfaceBake':{'source':native, 'recipe':identity},
        }, state
        return key

    def bake_terrain(self, slots, fit):
        mask = self.image(slots[0], 'L')
        width = max(128, min(512, mask.shape[1] * 4))
        height = max(128, min(512, mask.shape[0] * 4))
        u, v = np.meshgrid((np.arange(width) + .5) / width, (np.arange(height) + .5) / height)
        domain = np.c_[u.ravel(), v.ravel()]
        detail_uv = np.c_[domain, np.ones(len(domain))] @ fit
        return self.composite_terrain(slots, width, height, domain, detail_uv)

    def composite_terrain(self, slots, width, height, domain, detail_uv):
        mask = self.image(slots[0], 'L')
        base = self.image(slots[1], 'RGB')
        detail = self.image(slots[3], 'RGB')
        colour_a = sample(base, detail_uv, repeat=True)
        colour_b = sample(detail, detail_uv, repeat=True)
        weight = sample(mask[..., None], domain, repeat=False)
        linear_a = np.where(colour_a <= .04045, colour_a / 12.92, ((colour_a + .055) / 1.055) ** 2.4)
        linear_b = np.where(colour_b <= .04045, colour_b / 12.92, ((colour_b + .055) / 1.055) ** 2.4)
        result = linear_a + (linear_b - linear_a) * weight
        result = np.where(result <= .0031308, result * 12.92, 1.055 * np.maximum(0, result) ** (1 / 2.4) - .055)
        return opaque_dds_mips(np.rint(np.clip(result, 0, 1) * 255).astype('u1').reshape(height,width,3))

    def _apply_piece(self, row, piece, run, binding):
        original, owner, order, lighting, _ = row
        untouched = (original, owner, order, lighting, piece)
        if not binding:
            return untouched
        if binding['kind'] == 'shadow':
            data = struct.pack('<5I', 4, 4, 0x41424752, 1, 1) + bytes(64)
            key = self.register(('vertex-shadow',), 'Undercover vertex-shadow mesh', 0, (1,0,3,0), data)
            self.counts['shadowVolumeRuns'] += 1
            return key, owner, 0, lighting, piece
        start, rest = divmod(binding['uvOffset'], 84)
        channel = binding['nativeUv']
        if start < 0 or rest or channel not in (0, 1):
            raise ValueError('Invalid Undercover material UV address')
        values = self.uv[start:start + len(piece), :, 3:7]
        if run['Instance'] in self.mirrors:
            values = values[:, [0, 2, 1]]
        if not np.array_equal(values[..., 2 * channel:2 * channel + 2], piece['uv']):
            self.counts['unmatchedSurfaceRuns'] += 1
            return untouched
        source = binding['source']
        piece = piece.copy()
        if binding['kind'] == 'matte':
            path = self.root / f'{source}.texture'
            if not path.is_file():
                self.counts['missingMatteSourceRuns'] += 1
                return untouched
            key = self._aliases.get(('matte', source))
            state = (0, 0, 3, 0 if binding['name'].startswith('SGN_NAV') else 3)
            if key is None:
                data = path.read_bytes()
                state = (*to_dds(data)[1][:2], *state[2:])
                key = self.register(('matte', source), binding['name'], source, state, data)
            else:
                state = self.assets[key][2]
            piece['uv'] = values[..., :2]
            self.counts['matteRuns'] += 1
            self.counts['matteFaces'] += len(piece)
            return key, owner, int(bool(state[1])), lighting, piece

        slots = binding['slots']
        fit = fit_terrain_uv(values)
        if fit is None:
            # Preserve high-resolution repeat UV for the base when the two
            # source mappings do not admit a safe single texture bake.
            base = self.aliases.get(slots[1])
            self.counts['terrainBaseOnlyRuns'] += 1
            if base is None or (base == original and channel == 1):
                return untouched
            piece['uv'] = values[..., 2:]
            self.counts['terrainBaseUvCorrectedRuns'] += 1
            return base, owner, 0, lighting, piece
        identity = ('terrain', slots[0], slots[1], slots[3], tuple(fit.ravel()))
        key = self._aliases.get(identity)
        if key is None:
            try:
                data = self.bake_terrain(slots, fit)
            except FileNotFoundError:
                self.counts['missingTerrainSourceRuns'] += 1
                return untouched
            key = self.register(identity, binding['names'][1], slots[1], (0, 0, 3, 0), data)
        piece['uv'] = np.clip(values[..., :2], 0, 1)
        self.counts['terrainCompositeRuns'] += 1
        self.counts['terrainCompositeFaces'] += len(piece)
        return key, owner, 0, lighting, piece

    def apply(self, section, rows):
        selected = self.plans.get(section)
        if not selected:
            return rows
        by_alias = defaultdict(list)
        for i, row in enumerate(rows):
            by_alias[row[0]].append(i)
        replacements = {}
        for batch, uv in _native_uv(self.pages[section], selected):
            alias = self.aliases.get(batch[1]) if batch[1] else 0
            valid = [i for i in by_alias[alias] if i not in replacements and
                     len(rows[i][4]) == len(uv) and np.array_equal(rows[i][4]['uv'], uv)]
            if len(valid) != 1:
                self.counts['unmatchedSurfaceBatches'] += 1
                continue
            index = valid[0]
            row = rows[index]
            parts, at = [], 0
            for run, binding in selected[batch]:
                start, count = run['FirstFace'], run['Faces']
                if start != at or at + count > len(uv):
                    raise ValueError('Invalid Undercover surface ranges')
                parts.append(self._apply_piece(row, row[4][start:start + count], run, binding))
                at += count
            if at != len(uv):
                raise ValueError('Incomplete Undercover surface ranges')
            groups, faces = [], []
            for part in parts:
                head = part[:4]
                if not groups or groups[-1] != head:
                    groups.append(head)
                    faces.append([])
                faces[-1].append(part[4])
            replacements[index] = [(*head, np.concatenate(group) if len(group) > 1 else group[0])
                                   for head, group in zip(groups, faces)]
        return [part for i, row in enumerate(rows) for part in replacements.get(i, [row])]
