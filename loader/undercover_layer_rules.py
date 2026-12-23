"""Read Undercover layer ownership from native model ranges."""

from collections import defaultdict
import json

import numpy as np


BARRIER_BATCHES = {'RaceBarriers': 9, 'BarrierWalls': 11}
RACE_BARRIER_MODELS = frozenset({
    'XWU_YELLOWBARRIER_1A_00',
    'XWU_YELLOWRACEBARRIER4M_1A_00',
    'XWU_YELLOWRACEBARRIER8M_1A_00',
})


def race_barrier(run):
    # The native BarrierWalls category also includes permanent walls, railings
    # and fences. Event membership and the verified yellow race models identify
    # the scenery controlled by the MW race barrier switch.
    return run['Layer'] == 'RaceBarriers' or (
        run['Layer'] == 'BarrierWalls' and run['Name'].upper() in RACE_BARRIER_MODELS)


def barrier_ranges(mesh):
    """Yield the race barrier runs within each native (layer, texture) batch."""
    ranges = defaultdict(list)
    runs = json.loads(mesh.with_suffix('.models.json').read_bytes())
    for run in runs:
        if not race_barrier(run):
            continue
        layer = BARRIER_BATCHES[run['Layer']]
        start = run['FirstFace']
        ranges[layer, run['Texture']].append((start, start + run['Faces']))
    return ranges


def barrier_mask(ranges, layer, texture, face_count):
    mask = np.zeros(face_count, dtype=bool)
    for start, stop in ranges.get((layer, texture), ()):
        if not 0 <= start < stop <= face_count:
            raise ValueError(f'Invalid native barrier range for {texture:08x}')
        mask[start:stop] = True
    return mask
